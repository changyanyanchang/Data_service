"""Independent content checks for the three exchange formats registered by the local platform."""
import json
import math
import re
import struct
from decimal import Decimal, InvalidOperation
from io import StringIO


class ConversionFailure(Exception):
    def __init__(self, code, detail):
        super().__init__(detail)
        self.code = code


def malformed(detail):
    raise ConversionFailure("SoftFileParseError", detail)


def wrong_format(detail):
    raise ConversionFailure("SoftDataFormatError", detail)


def unique_fields(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            malformed("Duplicate strata JSON property")
        result[key] = value
    return result


def _strata_objects(stream):
    # Parse one array element at a time, even when the entire array is on one line.
    characters = (c for block in iter(lambda: stream.read(65536), "") for c in block)

    def token():
        return next((c for c in characters if c not in " \n\r\t"), "")

    if token() != "[":
        wrong_format("Registered strata exchange expects a JSON record array")
    first = token()
    while first == "{":
        # Keep only one record, independent of the number of wells or rows in the file.
        record = StringIO()
        record.write(first)
        depth, quoted, escaped = 1, False, False
        for c in characters:
            record.write(c)
            if quoted:
                if escaped:
                    escaped = False
                elif c == "\\":
                    escaped = True
                elif c == '"':
                    quoted = False
            elif c == '"':
                quoted = True
            elif c in "[{":
                depth += 1
            elif c in "]}":
                depth -= 1
                if not depth:
                    break
        else:
            malformed("Incomplete strata JSON record")
        try:
            item = json.loads(record.getvalue(), parse_float=Decimal, parse_int=Decimal,
                              object_pairs_hook=unique_fields, parse_constant=lambda _: malformed("Invalid JSON number"))
        except (InvalidOperation, ValueError, RecursionError):
            malformed("Invalid strata JSON record")
        yield item
        separator = token()
        if separator == "]" and not token():
            return
        if separator != ",":
            malformed("Invalid strata JSON array delimiter")
        first = token()
    wrong_format("Expected a nonempty array of strata records")


def validate_strata(path):
    # A02 井分层 rows 4–22. Unregistered or optional attributes are preserved
    # by the transfer; their presence does not invalidate the six required fields.
    strings = ("Well_Name", "Strata_Name", "STRATA_LEVEL")
    numbers = ("Bottom_MD", "Longitude", "Latitude")
    with path.open(encoding="utf-8-sig") as stream:
        for item in _strata_objects(stream):
            for key in strings + numbers:
                value = item.get(key)
                if value is None or (isinstance(value, str) and not value.strip()):
                    raise ConversionFailure("ItemValueNUllError", "Missing required strata field " + key)
                if key in strings and not isinstance(value, str):
                    wrong_format("Expected text for strata field " + key)
                if key in numbers and not (isinstance(value, Decimal) and value.is_finite()):
                    wrong_format("Expected a finite number for strata field " + key)


def validate_las(path):
    version = False
    unwrapped = False
    section = ""
    curves = samples = 0
    with path.open("rb") as stream:
        for line in stream:
            text = line.removeprefix(b"\xef\xbb\xbf").strip()
            if not text or text.startswith(b"#"):
                continue
            if text.startswith(b"~"):
                section = text[1:2].decode("latin-1").upper()
            elif section == "V" and re.match(rb"^VERS\s*\.", text, re.I):
                version = bool(re.match(rb"^VERS\s*\.\s*2(?:\.0+)?(?:\s|:|$)", text, re.I))
            elif section == "V" and re.match(rb"^WRAP\s*\.", text, re.I):
                unwrapped = bool(re.match(rb"^WRAP\s*\.\s*NO(?:\s|:|$)", text, re.I))
            elif section == "C" and b"." in text:
                curves += 1
            elif section == "A":
                try:
                    values = text.split()
                    if unwrapped and len(values) != curves:
                        malformed("Incomplete LAS sample row")
                    if not all(math.isfinite(float(v)) for v in values):
                        malformed("Nonfinite LAS sample")
                except (ValueError, OverflowError):
                    malformed("Malformed LAS sample")
                samples += len(values)
    if not version or not curves or not samples or samples % curves:
        wrong_format("Expected a LAS 2.0 header, curve definitions and complete sample records")


def validate_segy(path):
    # Binary header format codes determine samples' widths independently of synthetic trace values.
    widths = {1:4, 2:4, 3:2, 4:4, 5:4, 6:8, 7:3, 8:1, 9:8, 10:4, 11:2, 12:8, 15:3, 16:1}
    size = path.stat().st_size
    with path.open("rb") as stream:
        stream.seek(3200)
        header = stream.read(400)
        if len(header) != 400:
            malformed("Truncated SEG-Y header")
        order = next((o for o in (">", "<") if struct.unpack_from(o+"H", header, 24)[0] in widths), None)
        if order is None:
            wrong_format("Invalid SEG-Y sample format")
        width = widths[struct.unpack_from(order+"H", header, 24)[0]]
        default_samples = struct.unpack_from(order+"H", header, 20)[0]
        revision = header[300]  # major/minor are separate one-byte fields
        extended = struct.unpack_from(order+"h", header, 304)[0] if revision else 0
        if size < 3840 + width:
            malformed("Missing SEG-Y trace data")
        if extended < -1:
            malformed("Invalid SEG-Y extended textual header count")
        first_offset = 0
        traces_end = size
        if revision >= 2:
            first_offset = struct.unpack_from(order+"Q", header, 320)[0]
            trailers = struct.unpack_from(order+"i", header, 328)[0]
            additional = struct.unpack_from(order+"h", header, 306)[0]
            default_samples = struct.unpack_from(order+"I", header, 68)[0] or default_samples
            if additional or trailers < 0:
                raise ConversionFailure("DataModelMappingMissError",
                                        "SEG-Y additional trace headers or uncounted trailers require a layout profile")
            traces_end -= 3200 * trailers
        if first_offset:
            if first_offset < 3600:
                malformed("Invalid SEG-Y first trace offset")
            stream.seek(first_offset)
        elif extended == -1:
            while True:
                text = stream.read(3200)
                if len(text) != 3200:
                    malformed("Missing SEG-Y end-text stanza")
                if b"((SEG: EndText))" in text or "((SEG: EndText))".encode("cp500") in text:
                    break
        else:
            stream.seek(3600 + 3200 * extended)
        traces = 0
        while stream.tell() < traces_end:
            trace = stream.read(240)
            if len(trace) != 240:
                malformed("Truncated SEG-Y trace header")
            samples = struct.unpack_from(order+"H", trace, 114)[0] or default_samples
            if not samples or stream.tell() + samples * width > traces_end:
                malformed("Incomplete SEG-Y trace samples")
            stream.seek(samples * width, 1)
            traces += 1
        if not traces:
            malformed("Missing SEG-Y traces")


VALIDATORS = {"sim-strata": validate_strata, "sim-logs": validate_las, "sim-seismic": validate_segy}
