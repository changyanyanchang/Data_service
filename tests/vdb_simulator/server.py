"""Start the local-only VDB protocol fixture and its isolated workstation helper."""
import argparse
import hmac
import json
import os
import secrets
import shutil
import socket
import sqlite3
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, quote, unquote, urlsplit

from protocol_io import ContractError, MultipartReader, integer, length, read_json, require, shape
from store import PACKAGE, PROJECT, RECIPIENT, SCENARIO, SCENE_BATCH, SOFTWARE, VERSION, Platform, page

PREFIX="/vdb/sim"
# Simulated collaborative-platform sign-in, with no relation to real credentials.
LOCAL_PLATFORM_SESSION="synthetic-collaboration-session-v1"
PLATFORM_SOFTWARE="paleo-vdb-receiver"
FIXTURE_LOGIN="sim-workstation-operator"


class LocalServer(ThreadingHTTPServer):
    daemon_threads=True
    def __init__(self,port):
        super().__init__(("127.0.0.1",port),Handler)


class Simulator:
    def __init__(self,directory,prepublish,lose_first,delegated_ticket=None):
        self.store=Platform(directory,prepublish)
        self.lose_first=lose_first
        self.lock=threading.Lock()
        self.tickets={role:secrets.token_urlsafe(32) for role in ("workstation","platform")}
        self.granted=threading.Event()
        self.provisioning=delegated_ticket is not None
        if self.provisioning:
            self.tickets["workstation"]=delegated_ticket
        else:
            self.granted.set()
        with self.store.session() as db:
            db.execute("""CREATE TABLE IF NOT EXISTS wire_audit(
                id INTEGER PRIMARY KEY,listener TEXT,role TEXT,method TEXT,route TEXT,outcome TEXT,
                request_bytes INTEGER,response_bytes INTEGER,duration_ms INTEGER)""")

    def consume_fault(self):
        with self.lock:
            take=self.lose_first
            self.lose_first=False
            return take


class Handler(BaseHTTPRequestHandler):
    # The fixture intentionally exposes no upstream transport and logs no headers.
    protocol_version="HTTP/1.0"
    def log_message(self,*args):
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(45)

    def do_GET(self):
        self.dispatch("GET")

    def do_POST(self):
        self.dispatch("POST")

    def do_PUT(self):
        self.reply(None,405,1,"method not defined by this fixture profile")

    def reply(self,data,http=200,code=0,msg=""):
        body=json.dumps({"code":code,"data":data,"msg":msg},ensure_ascii=False).encode("utf-8")
        self.outcome="success" if http==200 and code==0 else "rejected"
        self.response_bytes=len(body)
        self.send_response(http)
        self.send_header("Content-Type","application/json")
        self.send_header("Content-Length",str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def dispatch(self,method):
        started=time.monotonic()
        self.outcome="interrupted"
        self.response_bytes=0
        role="unauthenticated"
        route="unknown"
        try:
            state=self.server.simulator
            addr=urlsplit(self.path)
            require(not addr.scheme and not addr.netloc, "absolute target not allowed")
            params=parse_qs(addr.query,keep_blank_values=True)
            require(all(len(v)==1 for v in params.values()),"duplicate query parameter")
            query={k:v[0] for k,v in params.items()}
            if self.server.helper:
                require(method=="POST" and not query and addr.path in ("/getTicket","/save"),"unknown helper request")
                route=addr.path
                require(not self.headers.get("Ticket"),"Ticket header sent to helper")
                data=read_json(self)
                if route=="/save":
                    require(state.provisioning,"no delegated test grant is pending")
                    shape(data,("domain","ticket","loginName"))
                    require(data["domain"]==state.base and data["loginName"]==FIXTURE_LOGIN
                            and isinstance(data["ticket"],str)
                            and hmac.compare_digest(data["ticket"].encode(),state.tickets["workstation"].encode()),
                            "grant does not match local simulation")
                    state.granted.set()
                    self.reply(None,msg="保存成功（Save success）")
                    return
                shape(data,("software","softwareVersion"))
                require((data["software"],data["softwareVersion"])==(SOFTWARE,VERSION),"unregistered software")
                require(state.granted.is_set(),"Credential not found")
                self.reply({**data,"domain":state.base,"ticket":state.tickets["workstation"]})
                return
            require(addr.path.startswith(PREFIX+"/"),"unknown request prefix")
            endpoint=addr.path[len(PREFIX):]
            # Never log query strings, incoming headers or arbitrary user paths.
            if endpoint.startswith("/exchange/downloadFile/"):
                route="/exchange/downloadFile/{fileId}"
            elif endpoint in ("/user/generateVDBTicket","/resource/modelResources","/exchange/packageNameList",
                    "/basic/sourceList","/basic/relatedSoftwareList","/user/getDeptTree","/exchange/getResourceList",
                    "/exchange/downloadResources","/exchange/getDownloadStatus","/exchange/uploadFile",
                    "/exchange/getMultipartlargefile","/exchange/multipartUploadlargefile","/exchange/mergeChunkedfiles",
                    "/exchange/saveResourceList","/exchangeResource/oioToSoftware","/pushDataMsg/resourceList",
                    "/exchange/searchAllPackageList","/exchange/getResourceListBySynergistic"):
                route=endpoint
            if (method,endpoint)==("GET","/user/generateVDBTicket"):
                shape(query,("software","softwareVersion"))
                require((query["software"],query["softwareVersion"])==(PLATFORM_SOFTWARE,VERSION),"unknown platform")
                if self.headers.get("Authorization")!="Bearer "+LOCAL_PLATFORM_SESSION:
                    self.reply(None,401,1,"synthetic platform session required")
                    return
                self.reply(state.tickets["platform"])
                return
            token=self.headers.get("Ticket","").encode("utf-8")
            role=next((k for k,v in state.tickets.items() if hmac.compare_digest(v.encode(),token)),None)
            if not role:
                self.reply(None,401,1,"local session expired or absent")
                return
            with state.store.session() as db:
                if method=="GET" and endpoint.startswith("/exchange/downloadFile/"):
                    require(not query,"unexpected download parameter")
                    self.download(db,unquote(endpoint.split("/")[-1]),role)
                    return
                result=self.operation(db,role,method,endpoint,query,state.store)
            # Emulate a committed POST whose reply never reached the workstation.
            if endpoint=="/exchange/saveResourceList" and state.consume_fault():
                self.outcome="committed-reply-interrupted"
                self.response_bytes=8
                self.send_response(200)
                self.send_header("Content-Type","application/json")
                self.send_header("Content-Length","100")
                self.end_headers()
                self.wfile.write(b'{"code":')
                self.wfile.flush()
                self.close_connection=True
                return
            self.reply(result)
        except (ContractError,ValueError,UnicodeError) as exc:
            self.reply(None,200,1,str(exc))
        except (ConnectionError,socket.timeout):
            self.close_connection=True
        except (OSError,sqlite3.Error):
            self.reply(None,500,1,"local simulator storage operation failed")
        finally:
            size=self.headers.get("Content-Length","0")
            declared=int(size) if size.isascii() and size.isdigit() and len(size)<19 else None
            with self.server.simulator.store.session() as audit:
                audit.execute("INSERT INTO wire_audit(listener,role,method,route,outcome,request_bytes,response_bytes,duration_ms) "
                              "VALUES(?,?,?,?,?,?,?,?)",("helper" if self.server.helper else "platform",
                              role or "unauthenticated",method,route,self.outcome,declared,self.response_bytes,
                              round((time.monotonic()-started)*1000)))

    def download(self,db,fid,role):
        require(fid and "/" not in fid and "\\" not in fid,"invalid file identifier")
        f=db.execute("SELECT * FROM files WHERE id=?",(fid,)).fetchone()
        require(f,"unknown file")
        if role=="platform":
            require(any(fid in json.loads(row["files"]) for row in db.execute(
                "SELECT files FROM converted_uploads")), "result conversion incomplete")
        self.send_response(200)
        self.send_header("Content-Type","application/octet-stream")
        self.send_header("Content-Disposition","attachment; filename*=UTF-8''"+quote(f["name"],safe=""))
        self.send_header("Content-Length",str(f["size"]))
        self.end_headers()
        with (self.server.simulator.store.blobs/f["sha"]).open("rb") as fp:
            shutil.copyfileobj(fp,self.wfile,1024*1024)
        self.outcome="success"
        self.response_bytes=f["size"]

    @staticmethod
    def pagination(q):
        for k in ("current","size"):
            require(q[k].isdigit() and len(q[k])<=9,"invalid page")
        return integer(int(q["current"])),integer(int(q["size"]))

    def operation(self,db,role,method,ep,q,platform):
        if role=="platform":
            return self.collaboration(db,method,ep,q,platform)
        if (method,ep)==("GET","/resource/modelResources"):
            shape(q,("upload",),("packageId","relatedSoftwareId"))
            require(q["upload"] in ("true","false"),"upload direction must be explicit")
            if q.get("packageId",PACKAGE)!=PACKAGE or q.get("relatedSoftwareId","sim-receiver")!="sim-receiver":
                return []
            return platform.models("upload" if q["upload"] == "true" else "download")
        if (method,ep)==("GET","/exchange/packageNameList"):
            shape(q,("current","size"),("software","creator"))
            rows=[{"id":PACKAGE,"packageName":"Synthetic scene input","software":SOFTWARE,"creator":"sim-user"}]
            if q.get("software",SOFTWARE) not in (SOFTWARE,"sim-source") or q.get("creator","sim-user")!="sim-user":
                rows=[]
            return page(rows,*self.pagination(q))
        require(not q,"unexpected query parameter")
        if (method,ep)==("GET","/basic/sourceList"):
            return [{"softwareId":"sim-source","softwareName":"Synthetic source","software":SOFTWARE,"versionEx":VERSION}]
        if (method,ep)==("POST","/basic/relatedSoftwareList"):
            require(length(self,0)==0,"unexpected related-software body")
            return [{"softwareId":"sim-receiver","softwareName":"Synthetic receiver","software":PLATFORM_SOFTWARE,"versionEx":VERSION}]
        if (method,ep)==("POST","/user/getDeptTree"):
            require(length(self,0)==0,"unexpected organization query body")
            return [{"userList":[{"username":RECIPIENT}],"children":[]}]
        require(method=="POST","method not defined")
        controls={"/exchange/getResourceList":platform.listing,"/exchange/downloadResources":platform.convert,
            "/exchange/getDownloadStatus":platform.statuses,"/exchange/saveResourceList":platform.submit,
            "/exchange/getMultipartlargefile":platform.task}
        if ep in controls:
            return controls[ep](db,read_json(self))
        with tempfile.TemporaryDirectory(dir=platform.root) as tmp:
            if ep=="/exchange/uploadFile":
                fields=MultipartReader(self).parse(tmp,{"fileContent"},"fileContent")
                return platform.upload(db,fields["fileContent"])
            if ep=="/exchange/multipartUploadlargefile":
                fields=MultipartReader(self).parse(tmp,{"partData","fileId","partNumber"},"partData")
                return platform.part(db,fields)
            if ep=="/exchange/mergeChunkedfiles":
                return platform.merge(db,read_json(self),tmp)
        raise ContractError("endpoint outside the local test profile")

    def collaboration(self,db,method,ep,q,platform):
        if (method,ep)==("POST","/exchangeResource/oioToSoftware"):
            require(not q,"unexpected push parameter")
            return platform.push(db,read_json(self))
        if (method,ep)==("POST","/pushDataMsg/resourceList"):
            shape(q,("pushDataBachId",))
            require(length(self,0)==0,"unexpected batch query body")
            results=[]
            for r in db.execute("SELECT s.*,r.body FROM scene s JOIN resources r ON r.id=s.resource WHERE s.batch=?",(q["pushDataBachId"],)):
                item=json.loads(r["body"])
                results.append({"id":r["resource"],"resourceId":r["resource"],"pushDataId":r["batch"],"status":r["status"],
                                **{k:item[k] for k in ("bo","bot","typeId")}})
            return results
        if (method,ep)==("GET","/exchange/searchAllPackageList"):
            shape(q,("current","size"),("software","creator"))
            rows=[{"id":r[0],"packageName":"Synthetic results","creator":"sim-user","software":SOFTWARE,"softwareVerison":VERSION}
                  for r in db.execute("SELECT DISTINCT submission FROM converted_uploads ORDER BY submission")]
            if q.get("software",SOFTWARE)!=SOFTWARE or q.get("creator","sim-user")!="sim-user":
                rows=[]
            result=page(rows,*self.pagination(q))
            result["pages"]=(len(rows)+result["size"]-1)//result["size"]
            return result
        if (method,ep)==("GET","/exchange/getResourceListBySynergistic"):
            shape(q,("current","size"),("packageId","source","creator"))
            models={m["typeId"]:m for m in platform.models()}
            items=[]
            for r in db.execute("SELECT * FROM converted_uploads ORDER BY id"):
                if q.get("packageId",r["submission"])!=r["submission"]:
                    continue
                if q.get("source",SOFTWARE)!=SOFTWARE or q.get("creator","sim-user")!="sim-user":
                    continue
                body=json.loads(r["body"])
                for fid in json.loads(r["files"]):
                    items.append({"id":r["resource"],"typeCode":models[r["type"]]["typeCode"],"typeName":models[r["type"]]["typeName"],
                                  "resourceName":body["resourceName"],"bo":body["bo"],"bot":body["bot"],"source":SOFTWARE,"vdbFileId":fid})
            return page(items,*self.pagination(q))
        raise ContractError("endpoint outside the local collaborative-platform profile")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state",required=True,type=Path)
    parser.add_argument("--helper-port",type=int,default=19876)
    parser.add_argument("--port",type=int,default=19877)
    parser.add_argument("--ready-file",type=Path)
    parser.add_argument("--wait-for-scene",action="store_true",help="Start new fixtures unpublished until a simulated scene push")
    parser.add_argument("--lose-first-submit-reply",action="store_true")
    parser.add_argument("--wait-for-grant",action="store_true",help="Require a matching synthetic /save before the first helper session")
    args=parser.parse_args()
    grant=os.environ.pop("PALEO_VDB_TEST_DELEGATED_TICKET",None) if args.wait_for_grant else None
    if args.wait_for_grant and not grant:
        parser.error("--wait-for-grant needs a synthetic ticket from the local test launcher")
    # Reserve both loopback listeners before changing any persistent simulator state.
    with LocalServer(args.helper_port) as helper, LocalServer(args.port) as api:
        state=Simulator(args.state,not args.wait_for_scene,args.lose_first_submit_reply,grant)
        state.base=f"http://127.0.0.1:{api.server_port}{PREFIX}"
        for server,is_helper in ((helper,True),(api,False)):
            server.simulator=state
            server.helper=is_helper
        ready={"helperPort":helper.server_port,"apiPort":api.server_port,"base":state.base,"pid":os.getpid()}
        helper_thread=threading.Thread(target=helper.serve_forever,daemon=True)
        helper_thread.start()
        if args.ready_file:
            tmp=args.ready_file.with_suffix(".tmp")
            tmp.write_text(json.dumps(ready),encoding="utf-8")
            os.replace(tmp,args.ready_file)
        print(json.dumps(ready),flush=True)
        try:
            api.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            helper.shutdown()
            helper_thread.join()


if __name__=="__main__":
    main()
