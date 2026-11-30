"""Run the real SDK and local-only worker against a separate simulated platform."""
import argparse
import hashlib
import http.client
import json
import os
import sqlite3
import subprocess
import sys
import tempfile
import time
from contextlib import closing
from pathlib import Path
from urllib.parse import urlencode

from server import LOCAL_PLATFORM_SESSION, PLATFORM_SOFTWARE, PREFIX
from store import PROJECT, SCENARIO, SCENE_BATCH, SOFTWARE, VERSION

SIDE_ID="90071992547409934"
RESULT_ID="sim-result-side-A"


def check(condition, detail):
    if not condition:
        raise RuntimeError(detail)


class LocalPeer:
    def __init__(self, port):
        self.port=port
        self.ticket=""

    def call(self, method, path, value=None, *, raw=False, headers=None, expect_rejection=False):
        # Direct loopback socket; neither HTTP proxies nor redirects are followed.
        with closing(http.client.HTTPConnection("127.0.0.1",self.port,timeout=20)) as client:
            h=dict(headers or {})
            body=None
            if self.ticket:
                h["Ticket"]=self.ticket
            if value is not None:
                h["Content-Type"]="application/json"
                body=json.dumps(value,ensure_ascii=False).encode("utf-8")
            client.request(method,PREFIX+path,body=body,headers=h)
            reply=client.getresponse()
            data=reply.read()
            check(reply.status==200,f"{path} returned HTTP {reply.status}")
            if raw:
                check(reply.getheader("Content-Disposition"),"missing file disposition")
                return data
            result=json.loads(data)
            if expect_rejection:
                check(type(result.get("code")) is int and result["code"] != 0,
                      f"{path}: expected a VDB business rejection")
                return result.get("msg", "")
            check(type(result.get("code")) is int and result["code"]==0,
                  f"{path}: {result.get('msg','invalid envelope')}")
            return result["data"]

    def login(self):
        self.ticket=self.call("GET","/user/generateVDBTicket?"+urlencode(
            {"software":PLATFORM_SOFTWARE,"softwareVersion":VERSION}),
            headers={"Authorization":"Bearer "+LOCAL_PLATFORM_SESSION})


def start_server(tmp, helper_port, api_port, *, lose_first_submit_reply=True, delegated_ticket=None):
    ready=tmp/"ready.json"
    command=[sys.executable,"-B",str(Path(__file__).with_name("server.py")),"--state",str(tmp/"platform"),
             "--helper-port",str(helper_port),"--port",str(api_port),"--ready-file",str(ready),
             "--wait-for-scene"]
    if lose_first_submit_reply:
        command.append("--lose-first-submit-reply")
    env=None
    if delegated_ticket is not None:
        command.append("--wait-for-grant")
        env=dict(os.environ, PALEO_VDB_TEST_DELEGATED_TICKET=delegated_ticket)
    server=subprocess.Popen(command,stdout=subprocess.DEVNULL,env=env)
    try:
        for _ in range(200):
            if ready.exists():
                return server,json.loads(ready.read_text(encoding="utf-8"))
            check(server.poll() is None,"local simulator could not reserve its ports or initialize fixtures")
            time.sleep(.05)
        raise RuntimeError("local simulator startup timed out")
    except BaseException:
        if server.poll() is None:
            server.terminate()
        server.wait()
        raise


def verify_received(peer):
    packages=peer.call("GET","/exchange/searchAllPackageList?current=1&size=100&software="+SOFTWARE)
    rows=[]
    for pkg in packages["records"]:
        source=peer.call("GET","/exchange/getResourceListBySynergistic?"+urlencode(
            {"packageId":pkg["id"],"current":1,"size":100}))
        rows.extend(r for r in source["records"] if r["id"]==RESULT_ID)
    check(len(rows)==1,"receiver expected exactly one submitted result")
    row=rows[0]
    check(row["typeCode"]=="VDB_3" and row["bo"]=="SYN-01-SIDE" and row["bot"]=="wellbore",
          "receiver found a different dataset or target")
    data=peer.call("GET","/exchange/downloadFile/"+row["vdbFileId"],raw=True)
    items=json.loads(data)
    check(isinstance(items,list) and len(items)==1,"wrong number of strata rows")
    item=items[0]
    check(item["Well_Name"]=="SYN-01" and item["Wellbore_Name"]=="SIDE-1"
          and item["MD"]==141.25 and item["Bottom_MD"]==155,"receiver did not read frozen revision A")
    return hashlib.sha256(data).hexdigest()


def run(driver, agent, tmp, helper_port, api_port, host_ui_verifier=None):
    server,ready=start_server(tmp,helper_port,api_port)
    try:
        root=tmp/"project"
        receipt=tmp/"receipt.json"
        env=dict(os.environ, PALEO_VDB_SIM_HELPER_PORT=str(ready["helperPort"]), PALEO_VDB_SIM_API_PORT=str(ready["apiPort"]))
        def drive(stage,output,*args):
            subprocess.run([str(driver),stage,str(agent),str(root),str(output),*args],check=True,timeout=120,env=env)
        drive("--seed-main",tmp/"main-before.json")
        main_before=json.loads((tmp/"main-before.json").read_text(encoding="utf-8"))
        check(main_before["bore"]=="main" and main_before["name"]=="SYN-A" and main_before["top"]==100.25
              and main_before["bottom"]==108.75 and main_before["depthType"]=="MD" and main_before["unit"]=="m"
              and all(int(main_before[k])>0 for k in ("wellId","sourceId","trackId","intervalId")),
              "Independent main-bore control missing before scene push")
        peer=LocalPeer(ready["apiPort"])
        peer.login()
        check(peer.call("POST","/exchangeResource/oioToSoftware",{
            "dataSource":"sim-source","dtoList":[{"id":SIDE_ID,"typeId":"sim-strata","inputFormat":"json"}],
            "projectId":PROJECT,"scenarioId":SCENARIO,"software":SOFTWARE}) is True,"push not accepted")
        published=peer.call("POST","/pushDataMsg/resourceList?pushDataBachId="+SCENE_BATCH)
        check(len(published)==1 and published[0]["resourceId"]==SIDE_ID and published[0]["status"]=="SUCCESS",
              "unexpected scene membership")
        drive("--exercise",receipt)
        check(json.loads(receipt.read_text(encoding="utf-8"))["mainBefore"]==main_before,
              "Main-bore baseline changed between scene push and reception")
        # Simulated operator consults the independent platform's accepted-operation
        # journal after losing the response. This is deliberately outside the VDB API.
        db_path=(tmp/"platform"/"simulator.sqlite").as_uri()+"?mode=ro"
        with closing(sqlite3.connect(db_path,uri=True)) as db:
            rows=db.execute("SELECT id,type FROM logs WHERE direction='up' AND resource=?",(RESULT_ID,)).fetchall()
        check(len(rows)==1 and rows[0][1]=="sim-strata","operator could not establish unique external acceptance")
        drive("--resume",receipt,rows[0][0])
        digest=verify_received(peer)
        drive("--ack",receipt,"Independent local receiver verified SHA-256 "+digest)
        if host_ui_verifier:
            subprocess.run([str(host_ui_verifier), str(root), str(receipt), str(tmp/"host-window.json")],
                           check=True, timeout=90, env=env)
        main_after=json.loads((tmp/"main-after.json").read_text(encoding="utf-8"))
        check(main_after==main_before,"Main-bore control changed across side-bore edits, publication, or worker restart")
        with closing(sqlite3.connect(db_path,uri=True)) as db:
            summary=[dict(zip(("side","method","route","result","count"),r)) for r in db.execute(
                "SELECT listener,method,route,outcome,count(*) FROM wire_audit GROUP BY 1,2,3,4 ORDER BY 1,2,3,4")]
        posted=[r for r in summary if r["route"]=="/exchange/saveResourceList"]
        check(len(posted)==1 and posted[0]["count"]==1 and posted[0]["result"]=="committed-reply-interrupted",
              "unexpected repeat submission after losing the reply")
        (tmp/"wire-summary.json").write_text(json.dumps(summary,indent=2),encoding="utf-8")
        return {"source":SIDE_ID,"result":RESULT_ID,"receiverMd":141.25,"localLaterMd":142.75,
                "receiverSha256":digest,"submittedCopies":1,"status":"ReadBack",
                "mainBoreBeforeScene":main_before,"mainBoreAfterReadback":main_after}
    finally:
        server.terminate()
        server.wait(timeout=10)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--driver",required=True,type=Path)
    p.add_argument("--agent",required=True,type=Path)
    p.add_argument("--host-ui-verifier",type=Path,help="verify the same project from the desktop toolbar")
    p.add_argument("--helper-port",type=int,default=19876)
    p.add_argument("--port",type=int,default=19877)
    p.add_argument("--output",type=Path,help="new directory for persistent acceptance evidence")
    args=p.parse_args()
    if args.output:
        args.output.mkdir(parents=True,exist_ok=False)
        report=run(args.driver,args.agent,args.output.resolve(),args.helper_port,args.port,args.host_ui_verifier)
        (args.output/"readback.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    else:
        with tempfile.TemporaryDirectory(prefix="paleo-vdb-e2e-") as root:
            report=run(args.driver,args.agent,Path(root),args.helper_port,args.port,args.host_ui_verifier)
    print(json.dumps(report))
