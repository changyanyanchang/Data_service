"""Open a persistent loopback-only exchange window for an existing test build."""
import argparse
import http.client
import json
import os
import subprocess
import sys
import time
from contextlib import closing
from pathlib import Path

from store import SOFTWARE, VERSION


def executable(build, name):
    name += ".exe" if os.name=="nt" else ""
    for folder in (build, build/"vdb", build/"Release", build/"vdb"/"Release"):
        path=folder/name
        if path.is_file():
            return path.resolve()
    raise RuntimeError(f"Build target {name} first")


def match_existing(ready):
    if not ready.exists():
        return False
    info=json.loads(ready.read_text(encoding="utf-8"))
    if info.get("helperPort")!=19876 or info.get("base")!="http://127.0.0.1:19877/vdb/sim":
        return False
    try:
        with closing(http.client.HTTPConnection("127.0.0.1",19876,timeout=1)) as client:
            client.request("POST","/getTicket",json.dumps({"software":SOFTWARE,"softwareVersion":VERSION}),
                           {"Content-Type":"application/json"})
            body=json.loads(client.getresponse().read(16384))
            return body.get("code")==0 and body.get("data",{}).get("domain")==info["base"]
    except (OSError,ValueError,http.client.HTTPException):
        return False


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build",required=True,type=Path)
    p.add_argument("--directory",required=True,type=Path,help="dedicated local demonstration directory")
    p.add_argument("--project",type=Path,help="open a previously prepared acceptance project")
    args=p.parse_args()
    root=args.directory.resolve()
    root.mkdir(parents=True,exist_ok=True)
    agent=executable(args.build,"paleo_vdb_local_agent")
    driver=executable(args.build,"vdb_simulator_e2e")
    ui=executable(args.build,"paleo_vdb_local_window")
    ready=root/"server.json"
    background={"creationflags":subprocess.CREATE_NO_WINDOW} if os.name=="nt" else {"start_new_session":True}
    env=os.environ.copy()
    env.update({"PALEO_VDB_SIM_API_PORT":"19877","PALEO_VDB_SIM_HELPER_PORT":"19876"})
    if not match_existing(ready):
        new_ready=root/"server-start.json"
        new_ready.unlink(missing_ok=True)
        with (root/"server.log").open("ab") as log:
            proc=subprocess.Popen([sys.executable,"-B",str(Path(__file__).with_name("server.py")),
                                  "--state",str(root/"platform"),"--ready-file",str(new_ready)],
                                  env=env,stdout=log,stderr=log,**background)
        for _ in range(100):
            if new_ready.exists():
                new_ready.replace(ready)
                break
            if proc.poll() is not None:
                raise RuntimeError("Simulator did not start. Check server.log and the two loopback ports.")
            time.sleep(.1)
        if not match_existing(ready):
            proc.terminate();proc.wait()
            raise RuntimeError("The synthetic helper did not confirm this simulator")
    project=(args.project or root/"project").resolve()
    subprocess.run([str(driver),"--prepare",str(agent),str(project)],check=True,env=env,timeout=60)
    with (root/"window.log").open("ab") as log:
        window=subprocess.Popen([str(ui),str(project)],env=env,stdout=log,stderr=log)
    time.sleep(1)
    if window.poll() is not None:
        raise RuntimeError("The local window closed during startup. See window.log.")
    print(json.dumps({"windowPid":window.pid,"project":str(project),"service":json.loads(ready.read_text())},
                     ensure_ascii=False))


if __name__=="__main__":
    main()
