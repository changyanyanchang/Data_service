"""Bounded readers for the V2.7 JSON controls and multipart file bodies."""
import hashlib
import json
import re
from email import policy
from email.parser import BytesHeaderParser
from pathlib import Path
from uuid import uuid4


class ContractError(ValueError):
    pass


def require(ok, reason):
    if not ok:
        raise ContractError(reason)


def shape(value, required=(), optional=()):
    require(isinstance(value, dict), "expected a JSON object")
    require(set(required) <= value.keys(), "missing required field")
    require(value.keys() <= set(required) | set(optional), "unexpected field")


def string(value):
    require(isinstance(value, str) and bool(value.strip()), "expected a nonempty string")
    return value


def strings(value):
    require(isinstance(value, list) and value, "expected a nonempty array")
    result = [string(v) for v in value]
    require(len(set(result)) == len(result), "duplicate identifier")
    return result


def integer(value):
    require(type(value) is int and value > 0, "expected positive integer")
    return value


def filename(value):
    string(value)
    require(len(value.encode("utf-8")) <= 255 and value not in (".", "..")
            and not re.search(r'[/\\:\x00-\x1f\x7f"]', value), "invalid filename")
    return value


def length(request, max_bytes):
    raw = request.headers.get("Content-Length", "0")
    require(not request.headers.get("Transfer-Encoding") and re.fullmatch(r"[0-9]{1,20}", raw),
            "bounded Content-Length required")
    size = int(raw)
    require(0 <= size <= max_bytes, "content exceeds size limit")
    return size


def read_json(request):
    require(request.headers.get_content_type() == "application/json", "application/json required")
    n = length(request, 2 * 1024 * 1024)
    data = request.rfile.read(n)
    require(len(data) == n, "incomplete JSON")

    def unique(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate JSON key")
            result[key] = value
        return result
    try:
        return json.loads(data.decode("utf-8"), object_pairs_hook=unique,
                          parse_constant=lambda _: require(False, "nonfinite number"))
    except (UnicodeError, json.JSONDecodeError) as exc:
        raise ContractError("invalid UTF-8 JSON") from exc


class MultipartReader:
    """Consume exact boundaries while retaining at most one read window in RAM."""

    def __init__(self, request):
        require(request.headers.get_content_type() == "multipart/form-data", "multipart/form-data required")
        b = request.headers.get_boundary() or ""
        require(re.fullmatch(r"[a-zA-Z0-9'()+_,./:=?-]{1,70}", b), "invalid boundary")
        self.boundary = b.encode("ascii")
        self.stream = request.rfile
        self.left = length(request, 4_294_967_296 + 1024 * 1024)
        self.buffer = bytearray()

    def more(self):
        require(self.left, "truncated multipart body")
        data = self.stream.read(min(self.left, 65536))
        require(data, "truncated multipart body")
        self.left -= len(data)
        self.buffer.extend(data)

    def through(self, delim, limit):
        while True:
            pos = self.buffer.find(delim)
            if pos >= 0:
                require(pos <= limit, "part headers too large")
                value = bytes(self.buffer[:pos])
                del self.buffer[:pos + len(delim)]
                return value
            require(len(self.buffer) <= limit, "part headers too large")
            self.more()

    def part_data(self, write):
        delimiter = b"\r\n--" + self.boundary
        while True:
            pos = self.buffer.find(delimiter)
            if pos >= 0:
                while len(self.buffer) < pos + len(delimiter) + 2:
                    self.more()
                suffix = self.buffer[pos + len(delimiter):pos + len(delimiter) + 2]
                if suffix in (b"--", b"\r\n"):
                    write(self.buffer[:pos])
                    del self.buffer[:pos + len(delimiter) + 2]
                    return suffix == b"--"
                write(self.buffer[:pos + 2])
                del self.buffer[:pos + 2]
            else:
                count = max(0, len(self.buffer) - len(delimiter) + 1)
                if count:
                    write(self.buffer[:count])
                    del self.buffer[:count]
                self.more()

    def parse(self, folder, required, file_key):
        require(self.through(b"\r\n", 80) == b"--" + self.boundary, "wrong multipart opening")
        fields = {}
        while True:
            headers = BytesHeaderParser(policy=policy.default).parsebytes(
                self.through(b"\r\n\r\n", 8192) + b"\r\n\r\n")
            require(headers.get_content_disposition() == "form-data", "invalid part disposition")
            key = headers.get_param("name", header="Content-Disposition")
            require(key in required and key not in fields, "unknown or duplicate multipart field")
            if key == file_key:
                name = filename(headers.get_filename())
                path = Path(folder) / uuid4().hex
                digest = hashlib.sha256()
                with path.open("xb") as output:
                    def write(data):
                        output.write(data)
                        digest.update(data)
                    final = self.part_data(write)
                    fields[key] = (name, path, output.tell(), digest.hexdigest())
            else:
                buf = bytearray()
                def append(data):
                    require(len(buf) + len(data) <= 256, "text part too large")
                    buf.extend(data)
                final = self.part_data(append)
                fields[key] = buf.decode("utf-8")
            if final:
                break
        require(self.left <= 2, "unexpected multipart epilogue")
        if self.left:
            self.more()
        require(self.buffer in (b"", b"\r\n") and set(fields) == set(required), "incomplete multipart request")
        return fields
