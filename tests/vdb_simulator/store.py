"""Independent, durable model of the synthetic platform. No project SQLite imports."""
import hashlib
import json
import os
import shutil
import sqlite3
import tempfile
from contextlib import closing, contextmanager
from datetime import datetime
from pathlib import Path
from uuid import uuid4

from conversion import ConversionFailure, VALIDATORS
from fixtures import seed_resources
from protocol_io import ContractError, filename, integer, require, shape, string, strings

SOFTWARE = "paleo-vdb-fixture"
VERSION = "1.0.0"
RECIPIENT = "sim-reader"
SCENARIO = "sim-side-scenario"
SCENE_BATCH = "sim-scene-batch-1"
PACKAGE = "sim-package-1"
PROJECT = "sim-project"


def uid(prefix):
    return prefix + "-" + uuid4().hex


def now():
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S")


def page(rows, current, size):
    require(0 < integer(size) <= 1000 and integer(current), "invalid page")
    first = (current - 1) * size
    return {"current": current, "size": size, "total": len(rows), "records": rows[first:first + size]}


class Platform:
    def __init__(self, root, prepublish):
        self.root = Path(root).resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.path = self.root / "simulator.sqlite"
        require(self.path.exists() or not any(self.root.iterdir()), "use an empty or existing simulator directory")
        self.blobs = self.root / "blobs"
        self.blobs.mkdir(exist_ok=True)
        with self.session() as db:
            db.execute("PRAGMA journal_mode=WAL")
            db.executescript("""
            CREATE TABLE IF NOT EXISTS config(key TEXT PRIMARY KEY,value TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS files(id TEXT PRIMARY KEY,name TEXT,sha TEXT,size INTEGER);
            CREATE TABLE IF NOT EXISTS resources(id TEXT PRIMARY KEY,type TEXT,body TEXT,files TEXT,
                                                 package TEXT,project TEXT,created TEXT,source TEXT,visible INTEGER);
            CREATE TABLE IF NOT EXISTS logs(id TEXT PRIMARY KEY,resource TEXT,type TEXT,files TEXT,
                        direction TEXT,checks INTEGER DEFAULT 0,submission TEXT,body TEXT,receivers TEXT);
            CREATE TABLE IF NOT EXISTS conversion_results(
                log_id TEXT PRIMARY KEY REFERENCES logs(id),state TEXT NOT NULL,error_type TEXT NOT NULL,message TEXT NOT NULL);
            CREATE VIEW IF NOT EXISTS converted_uploads AS
                SELECT l.* FROM logs l JOIN conversion_results o ON o.log_id=l.id
                WHERE l.direction='up' AND o.state='SUCCESS';
            CREATE TABLE IF NOT EXISTS tasks(id TEXT PRIMARY KEY,name TEXT,size INTEGER,width INTEGER,merged INTEGER DEFAULT 0);
            CREATE TABLE IF NOT EXISTS parts(id TEXT,number INTEGER,sha TEXT,size INTEGER,PRIMARY KEY(id,number));
            CREATE TABLE IF NOT EXISTS scene(batch TEXT,resource TEXT,status TEXT,PRIMARY KEY(batch,resource));
            """)
            old = db.execute("SELECT value FROM config WHERE key='version'").fetchone()
            require(old is None or old[0] == "1", "incompatible simulator state")
            db.execute("INSERT OR IGNORE INTO config VALUES('version','1')")
            self.seeds = seed_resources()
            self.type_codes = {s["typeId"]: s["typeCode"] for s in self.seeds}
            for item in self.seeds:
                rid = item["resourceId"]
                if db.execute("SELECT 1 FROM resources WHERE id=?", (rid,)).fetchone():
                    continue
                data = item["content"]
                sha = hashlib.sha256(data).hexdigest()
                require(sha == item["sha256"], "fixture digest mismatch")
                with tempfile.TemporaryDirectory(dir=self.root) as tmp:
                    path = Path(tmp) / "seed"
                    path.write_bytes(data)
                    self.save_blob(path, sha)
                fid = uid("file")
                db.execute("INSERT INTO files VALUES(?,?,?,?)", (fid, item["fileName"], sha, len(data)))
                row = {k: item[k] for k in ("resourceId", "resourceName", "typeId", "typeCode", "dataType", "bo", "bot", "crs")}
                db.execute("INSERT INTO resources VALUES(?,?,?,?,?,?,?,?,?)",
                           (rid, row["typeId"], json.dumps(row), json.dumps([fid]), PACKAGE, PROJECT, now(), "sim-source",
                            int(prepublish or not item["scene"])))
                if prepublish and item["scene"]:
                    db.execute("INSERT INTO scene VALUES(?,?,'SUCCESS')", (SCENE_BATCH, rid))
            for old_log in db.execute("SELECT l.* FROM logs l LEFT JOIN conversion_results o ON o.log_id=l.id "
                                      "WHERE l.checks>=3 AND o.log_id IS NULL"):
                self.conversion_result(db, old_log)

    @contextmanager
    def session(self):
        with closing(sqlite3.connect(self.path, timeout=15)) as db:
            db.row_factory = sqlite3.Row
            with db:
                yield db

    def save_blob(self, path, sha):
        dest = self.blobs / sha
        if not dest.exists():
            os.replace(path, dest)
        return dest

    def models(self, direction="download"):
        models = {}
        for item in self.seeds:
            if not item[direction]:
                continue
            tid = item["typeId"]
            model = models.setdefault(tid, {"typeId": tid, "typeCode": item["typeCode"], "typeName": tid,
                "typePath": "/sim/" + tid, "isTable": int(item["dataType"] == "json"),
                "metaFeilds": [], "botPts": {}})
            model["botPts"].setdefault(item["bot"], [])
        return list(models.values())

    def listing(self, db, query):
        shape(query, ("bot","current","size","types"),
              ("bos","projectId","packageId","startTime","endTime","source","creator","resourceName"))
        string(query["bot"])
        types = strings(query["types"])
        require(set(types) <= {m["typeId"] for m in self.models()}, "unauthorized types")
        objects = strings(query["bos"]) if "bos" in query else []
        result = []
        for r in db.execute("SELECT * FROM resources WHERE visible=1 ORDER BY id"):
            item = json.loads(r["body"])
            if item["bot"] != query["bot"] or r["type"] not in types or (objects and item["bo"] not in objects):
                continue
            if any(query.get(k) and query[k] != r[col] for k,col in (
                    ("projectId","project"),("packageId","package"),("source","source"))):
                continue
            if query.get("creator") not in (None,"","sim-user") or query.get("resourceName","") not in item["resourceName"]:
                continue
            if query.get("startTime","") > r["created"] or (query.get("endTime") and query["endTime"] < r["created"]):
                continue
            result.append(item)
        return page(result, query["current"], query["size"])

    def convert(self, db, body):
        shape(body, ("bot","typeId","resources"), ("crs",))
        require(isinstance(body["resources"], list) and body["resources"], "resources required")
        result = []
        seen = set()
        for item in body["resources"]:
            shape(item, ("resourceId",), ("bo","bot","resourceName"))
            rid = string(item["resourceId"])
            require(rid not in seen, "duplicate resource")
            seen.add(rid)
            r = db.execute("SELECT * FROM resources WHERE id=? AND type=? AND visible=1",(rid,body["typeId"])).fetchone()
            require(r and json.loads(r["body"])["bot"] == body["bot"], "resource outside requested dataset")
            require(all(item[k] == json.loads(r["body"])[k] for k in ("bo","bot","resourceName") if k in item),
                    "resource identity mismatch")
            lid = uid("log")
            db.execute("INSERT INTO logs(id,resource,type,files,direction) VALUES(?,?,?,?,'down')",(lid,rid,r["type"],r["files"]))
            result.append({"resourceId":rid,"logId":lid})
        return result

    def conversion_result(self, db, log):
        previous = db.execute("SELECT * FROM conversion_results WHERE log_id=?", (log["id"],)).fetchone()
        if previous:
            return previous
        state, error_type, message = "SUCCESS", "", ""
        try:
            validator = VALIDATORS.get(self.type_codes.get(log["type"]))
            if validator is None:
                raise ConversionFailure("DataModelMappingMissError", "No conversion model registered for dataset")
            for fid in json.loads(log["files"]):
                f = db.execute("SELECT sha,size FROM files WHERE id=?", (fid,)).fetchone()
                if not f or not (self.blobs / f["sha"]).is_file():
                    raise ConversionFailure("DataFileDownloadError", "Conversion input unavailable")
                path = self.blobs / f["sha"]
                if path.stat().st_size != f["size"]:
                    raise ConversionFailure("DataFileDownloadError", "Conversion input incomplete")
                digest = hashlib.sha256()
                with path.open("rb") as source:
                    while block := source.read(1024 * 1024):
                        digest.update(block)
                if digest.hexdigest() != f["sha"]:
                    raise ConversionFailure("DataFileDownloadError", "Conversion input checksum differs")
                validator(path)
        except ConversionFailure as exc:
            state, error_type, message = "FAIL", exc.code, str(exc)
        except UnicodeError:
            state, error_type, message = "FAIL", "SoftFileParseError", "Invalid exchange text encoding"
        except OSError:
            state, error_type, message = "FAIL", "DataFileServerError", "Conversion storage unavailable"
        db.execute("INSERT INTO conversion_results VALUES(?,?,?,?)", (log["id"],state,error_type,message))
        db.execute("UPDATE logs SET checks=? WHERE id=?", (3 if state == "SUCCESS" else 2, log["id"]))
        return db.execute("SELECT * FROM conversion_results WHERE log_id=?", (log["id"],)).fetchone()

    def statuses(self, db, ids):
        ids = strings(ids)
        # Concurrent polls must advance an individual log only once per request.
        db.execute("BEGIN IMMEDIATE")
        result = []
        for lid in reversed(ids):
            r = db.execute("SELECT * FROM logs WHERE id=?", (lid,)).fetchone()
            require(r, "unknown conversion log")
            item = {"id":lid,"resourceId":r["resource"],"typeId":r["type"]}
            if r["checks"] < 2:
                item["statusCode"] = ("WAIT", "PROCESS")[r["checks"]]
                db.execute("UPDATE logs SET checks=checks+1 WHERE id=?", (lid,))
            else:
                outcome = self.conversion_result(db, r)
                item["statusCode"] = outcome["state"]
                if outcome["state"] == "SUCCESS":
                    item["fileId"] = json.loads(r["files"])[0]
                else:
                    item.update(errorType=outcome["error_type"], errMsg=outcome["message"])
            result.append(item)
        return result

    def upload(self, db, part):
        name,path,size,sha = part
        require(0 < size < 4_000_000_000, "ordinary upload outside fixture profile")
        fid = uid("file")
        self.save_blob(path,sha)
        db.execute("INSERT INTO files VALUES(?,?,?,?)",(fid,name,sha,size))
        return fid

    def task(self, db, body):
        shape(body, ("fileName","totalSize","partSize"), ("fileId",))
        name, size, width = filename(body["fileName"]), integer(body["totalSize"]), integer(body["partSize"])
        count=(size+width-1)//width
        require(count<=65536 and width<=200*1024*1024, "part plan beyond local test budget")
        if "fileId" in body:
            fid=string(body["fileId"])
            old=db.execute("SELECT * FROM tasks WHERE id=?",(fid,)).fetchone()
            require(old and (old["name"],old["size"],old["width"])==(name,size,width), "changed multipart plan")
            if old["merged"]:
                return {"id":fid,"isMerge":True}
        else:
            fid=uid("multipart")
            db.execute("INSERT INTO tasks(id,name,size,width) VALUES(?,?,?,?)",(fid,name,size,width))
        present={r[0] for r in db.execute("SELECT number FROM parts WHERE id=?",(fid,))}
        return {"id":fid,"isMerge":False,"parts":[{"partNumber":n,"uploaded":n in present} for n in range(1,count+1)]}

    def part(self, db, body):
        fid=string(body["fileId"])
        require(body["partNumber"].isascii() and body["partNumber"].isdigit(), "invalid part number")
        number=integer(int(body["partNumber"]))
        task=db.execute("SELECT * FROM tasks WHERE id=?",(fid,)).fetchone()
        require(task and not task["merged"],"unknown or merged task")
        _,path,size,sha=body["partData"]
        require(size>0 and size==min(task["width"],task["size"]-(number-1)*task["width"]), "wrong part length")
        old=db.execute("SELECT sha FROM parts WHERE id=? AND number=?",(fid,number)).fetchone()
        require(old is None or old[0]==sha,"conflicting part content")
        self.save_blob(path,sha)
        db.execute("INSERT OR IGNORE INTO parts VALUES(?,?,?,?)",(fid,number,sha,size))
        return True

    def merge(self, db, body, folder):
        shape(body,("fileId",))
        fid=string(body["fileId"])
        task=db.execute("SELECT * FROM tasks WHERE id=?",(fid,)).fetchone()
        require(task,"unknown multipart task")
        if not task["merged"]:
            path=Path(folder)/"merged"
            actual=0
            digest=hashlib.sha256()
            with path.open("xb") as out:
                for number,r in enumerate(db.execute("SELECT * FROM parts WHERE id=? ORDER BY number",(fid,)),1):
                    require(number==r["number"],"missing part")
                    with (self.blobs/r["sha"]).open("rb") as inp:
                        while block:=inp.read(1024*1024):
                            out.write(block)
                            digest.update(block)
                            actual+=len(block)
            require(actual==task["size"],"missing part")
            sha=digest.hexdigest()
            self.save_blob(path,sha)
            db.execute("INSERT INTO files VALUES(?,?,?,?)",(fid,task["name"],sha,actual))
            db.execute("UPDATE tasks SET merged=1 WHERE id=?",(fid,))
        return "merged"

    def submit(self,db,body):
        shape(body,("resourceList",),("receivers",))
        people=strings(body["receivers"]) if "receivers" in body else []
        require(set(people) <= {RECIPIENT}, "unknown recipient")
        rows=body["resourceList"]
        require(isinstance(rows,list) and 0<len(rows)<=128,"invalid resource list")
        models={m["typeId"]:m for m in self.models("upload")}
        batch=uid("result-package")
        logs=[]
        seen=set()
        for item in rows:
            shape(item,("bo","bot","fileIds","resourceId","resourceName","typeId"),
                  ("workArea","epObject","epObjectType","crs","resourceDesc","metadatas"))
            for k in ("bo","bot","fileIds","resourceId","resourceName","typeId"):
                string(item[k])
            model=models.get(item["typeId"])
            require(model and item["bot"] in model["botPts"], "dataset or object type not authorized")
            require(not item.get("metadatas"), "fixture model has no registered metadata fields")
            rid=item["resourceId"]
            require(rid not in seen,"duplicate resource")
            seen.add(rid)
            files=strings(item["fileIds"].split(","))
            for fid in files:
                require(db.execute("SELECT 1 FROM files WHERE id=?", (fid,)).fetchone(), "file not available")
            lid=uid("log")
            db.execute("INSERT INTO logs(id,resource,type,files,direction,submission,body,receivers) VALUES(?,?,?,?,'up',?,?,?)",
                       (lid,rid,item["typeId"],json.dumps(files),batch,json.dumps(item),json.dumps(people)))
            logs.append(lid)
        return list(reversed(logs))

    def push(self,db,body):
        # Isolated fixture explicitly selects the request-image variant of §4.23.
        shape(body,("dataSource","dtoList","scenarioId"),("projectId","receivers","software","localMapping"))
        string(body["dataSource"])
        require(body["scenarioId"]==SCENARIO and body.get("projectId",PROJECT)==PROJECT and
                body.get("software",SOFTWARE)==SOFTWARE,"unknown synthetic scenario")
        require(isinstance(body["dtoList"],list) and body["dtoList"],"dtoList must be an array")
        allowed = {s["resourceId"]: s for s in self.seeds if s["scene"]}
        seen = set()
        for item in body["dtoList"]:
            shape(item,("id","typeId"),("crs","inputFormat"))
            rid=string(item["id"])
            seed=allowed.get(rid)
            require(seed and seed["typeId"] == item["typeId"], "dataset not registered for scene push")
            require(rid not in seen, "duplicate resource in scene push")
            seen.add(rid)
            if "inputFormat" in item:
                form = string(item["inputFormat"]).lower()
                require(form == seed["dataType"] or (seed["dataType"] == "sgy" and form in ("seg-y","segy")),
                        "input format differs from registered scene format")
            r=db.execute("SELECT * FROM resources WHERE id=? AND type=?",(rid,item["typeId"])).fetchone()
            require(r,"unknown synthetic source slice")
            db.execute("UPDATE resources SET visible=1,created=? WHERE id=?",(now(),rid))
            db.execute("INSERT OR REPLACE INTO scene VALUES(?,?,'SUCCESS')",(SCENE_BATCH,rid))
        return True
