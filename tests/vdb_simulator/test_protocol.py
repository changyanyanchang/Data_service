"""Independent V2.7 wire checks against running helper and platform processes."""
import hashlib
import http.client
import json
import sqlite3
import struct
import tempfile
import unittest
from contextlib import closing
from pathlib import Path

from acceptance import LocalPeer, start_server
from fixtures import group_resources, seed_resources
from group_expectations import GROUPS
from server import PREFIX
from store import PACKAGE, PROJECT, SCENARIO, SCENE_BATCH, SOFTWARE, VERSION


def request(port,method,path,body=None,headers=None):
    with closing(http.client.HTTPConnection("127.0.0.1",port,timeout=5)) as client:
        client.request(method,path,body,headers or {})
        reply=client.getresponse()
        return reply.status,dict(reply.getheaders()),reply.read()


def form(fields):
    boundary="vdb-test-boundary"
    parts=[]
    for key,name,data in fields:
        part=(f'--{boundary}\r\nContent-Disposition: form-data; name="{key}"')
        if name is not None:
            part+=f'; filename="{name}"'
        parts.append(part.encode()+b"\r\n\r\n"+data+b"\r\n")
    parts.append(f"--{boundary}--\r\n".encode())
    return b"".join(parts),"multipart/form-data; boundary="+boundary


class ProtocolTest(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name)
        self.server,self.ready=start_server(self.root,0,0)
        self.addCleanup(self.stop)
        self.api=self.ready["apiPort"]
        self.helper=self.ready["helperPort"]
        data=self.login(SOFTWARE,VERSION)
        self.ticket=data["data"]["ticket"]
        self.receiver=LocalPeer(self.api)
        self.receiver.login()

    def stop(self):
        if self.server.poll() is None:
            self.server.terminate()
        self.server.wait(timeout=5)

    def login(self,software,version):
        _,_,raw=request(self.helper,"POST","/getTicket",json.dumps({"software":software,"softwareVersion":version}),
                        {"Content-Type":"application/json"})
        return json.loads(raw)

    def control(self,method,path,body=None,ok=True):
        headers={"Ticket":self.ticket}
        if body is not None:
            headers["Content-Type"]="application/json"
            body=json.dumps(body)
        code,_,raw=request(self.api,method,PREFIX+path,body,headers)
        self.assertEqual(code,200)
        envelope=json.loads(raw)
        self.assertEqual(envelope["code"],0 if ok else 1,envelope.get("msg"))
        return envelope["data"]

    def multipart(self,path,fields,ok=True):
        body,ctype=form(fields)
        code,_,raw=request(self.api,"POST",PREFIX+path,body,{"Ticket":self.ticket,"Content-Type":ctype})
        self.assertEqual(code,200)
        env=json.loads(raw)
        self.assertEqual(env["code"],0 if ok else 1,env.get("msg"))
        return env["data"]

    def test_discovery_and_bytes(self):
        self.assertEqual(self.login("unregistered",VERSION)["code"],1)
        self.assertEqual(request(self.api,"GET",PREFIX+"/basic/sourceList")[0],401)
        self.control("GET","/resource/modelResources",ok=False)
        datasets=self.control("GET","/resource/modelResources?upload=false&packageId="+PACKAGE)
        self.assertEqual({m["typeCode"] for m in datasets},
                         {g["code"] for g in GROUPS if g["kind"]=="dataset" and g["download"] in ("JSON","LAS","SEG-Y")})
        uploads=self.control("GET","/resource/modelResources?upload=true&relatedSoftwareId=sim-receiver")
        self.assertEqual({m["typeCode"] for m in uploads},
                         {g["code"] for g in GROUPS if g["kind"]=="dataset" and g["upload"] in ("JSON","原始 LAS","原始 SEG-Y")})
        self.control("POST","/exchange/getResourceList",{"types":"sim-strata"},ok=False)
        available=seed_resources()
        scene_codes={g["code"] for g in GROUPS if g["kind"]=="dataset" and g["scene"] in ("JSON","LAS","SEG-Y")}
        scene=[s for s in available if s["typeCode"] in scene_codes]
        for s in available:
            if s["typeCode"] in scene_codes:
                continue
            with self.assertRaisesRegex(RuntimeError,"scene push"):
                self.receiver.call("POST","/exchangeResource/oioToSoftware",
                    {"scenarioId":SCENARIO,"dataSource":"sim-source","dtoList":[{"id":s["resourceId"],"typeId":s["typeId"]}]})
        batch="/pushDataMsg/resourceList?pushDataBachId="+SCENE_BATCH
        self.assertEqual(self.receiver.call("POST",batch),[])
        self.assertTrue(self.receiver.call("POST","/exchangeResource/oioToSoftware",
            {"scenarioId":SCENARIO,"dataSource":"sim-source","dtoList":[{"id":s["resourceId"],"typeId":s["typeId"]} for s in scene]}))
        self.assertCountEqual([row["resourceId"] for row in self.receiver.call("POST",batch)],[s["resourceId"] for s in scene])
        for fixture in available:
            query={"bot":fixture["bot"],"bos":[fixture["bo"]],"current":1,"size":5,"types":[fixture["typeId"]],
                   "packageId":PACKAGE,"projectId":PROJECT}
            visible=self.control("POST","/exchange/getResourceList",query)
            self.assertIn(fixture["resourceId"],[r["resourceId"] for r in visible["records"]])
            logs=self.control("POST","/exchange/downloadResources",{"bot":query["bot"],"typeId":fixture["typeId"],
                              "resources":[{"resourceId":fixture["resourceId"]}]})
            self.assertEqual(logs[0]["resourceId"],fixture["resourceId"])
            lid=logs[0]["logId"]
            self.control("POST","/exchange/getDownloadStatus",{"logIds":[lid]},ok=False)
            for step in ("WAIT","PROCESS","SUCCESS"):
                row=self.control("POST","/exchange/getDownloadStatus",[lid])[0]
                self.assertEqual(row["statusCode"],step)
            code,headers,raw=request(self.api,"GET",PREFIX+"/exchange/downloadFile/"+row["fileId"],headers={"Ticket":self.ticket})
            self.assertEqual(code,200)
            self.assertIn("Content-Disposition",headers)
            self.assertEqual(hashlib.sha256(raw).hexdigest(),fixture["sha256"])

    def test_parts_and_restart(self):
        route="/exchange/getMultipartlargefile"
        plan={"fileName":"bytes.las","totalSize":13,"partSize":8}
        self.control("POST",route,{**plan,"partSize":"8"},ok=False)
        task=self.control("POST",route,plan)["id"]
        def part(n,data,ok=True):
            self.multipart("/exchange/multipartUploadlargefile",[
                ("fileId",None,task.encode()),("partNumber",None,str(n).encode()),("partData","bytes.las",data)],ok)
        part(1,b"12345678")
        part(1,b"conflict",False)
        self.control("POST","/exchange/mergeChunkedfiles",{"fileId":task},ok=False)
        self.stop()
        (self.root/"ready.json").unlink()
        self.server,self.ready=start_server(self.root,self.helper,self.api)
        self.ticket=self.login(SOFTWARE,VERSION)["data"]["ticket"]
        resumed=self.control("POST",route,{**plan,"fileId":task})
        self.assertEqual(resumed["parts"],[{"partNumber":1,"uploaded":True},{"partNumber":2,"uploaded":False}])
        part(2,b"90123")
        self.control("POST","/exchange/mergeChunkedfiles",{"fileId":task})
        self.assertTrue(self.control("POST",route,{**plan,"fileId":task})["isMerge"])
        _,headers,raw=request(self.api,"GET",PREFIX+"/exchange/downloadFile/"+task,headers={"Ticket":self.ticket})
        self.assertIn("Content-Disposition",headers)
        self.assertEqual(raw,b"1234567890123")
        self.multipart("/exchange/uploadFile",[("wrong","x.json",b"{}")],False)
        # Six A02 required fields, each optional attribute may be absent. Extra A02
        # fields and valid zero/negative numbers exercise data outside the seeded wells.
        strata={"Well_Name":"OTHER","Strata_Name":"L2","STRATA_LEVEL":"段","Bottom_MD":0,
                "Longitude":-3.1,"Latitude":0,"Strata_Contact":"unconformable","True_Vertical_Depth":-1}
        payload=json.dumps([strata],ensure_ascii=False).encode()
        f=self.multipart("/exchange/uploadFile",[("fileContent","x.json",payload)])
        direct={"typeId":"sim-strata","bo":"SYN-01-SIDE","bot":"wellbore","resourceName":"test","resourceId":"result","fileIds":f}
        self.control("POST","/exchange/saveResourceList",{"resourceList":[{**direct,"fileIds":[f]}]},False)
        self.control("POST","/exchange/saveResourceList",{"resourceList":[direct],"receivers":["unknown"]},False)
        self.control("GET","/basic/relatedSoftwareList",ok=False)
        self.assertEqual(self.control("POST","/basic/relatedSoftwareList")[0]["softwareId"],"sim-receiver")
        self.assertEqual(self.control("POST","/user/getDeptTree")[0]["userList"][0]["username"],"sim-reader")
        other={**direct,"resourceId":"binary-result","typeId":"sim-logs","bo":"SYN-01","bot":"well","fileIds":task}
        with self.assertRaises((json.JSONDecodeError,http.client.IncompleteRead)):
            self.control("POST","/exchange/saveResourceList",{"resourceList":[direct,other],"receivers":["sim-reader"]})
        with closing(sqlite3.connect(self.root/"platform"/"simulator.sqlite")) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM logs WHERE direction='up'").fetchone()[0],2)
            ids=[r[0] for r in db.execute("SELECT id FROM logs WHERE direction='up'")]
        self.receiver.login()
        self.assertEqual(self.receiver.call("GET","/exchange/searchAllPackageList?current=1&size=20")["total"],0)
        for stage in ("WAIT","PROCESS"):
            rows=self.control("POST","/exchange/getDownloadStatus",ids)
            self.assertEqual({r["statusCode"] for r in rows},{stage})
        final=self.control("POST","/exchange/getDownloadStatus",ids)
        states={r["resourceId"]:r for r in final}
        self.assertEqual(states["result"]["statusCode"],"SUCCESS")
        self.assertEqual(states["binary-result"]["statusCode"],"FAIL")
        self.assertEqual(states["binary-result"]["errorType"],"SoftDataFormatError")
        self.assertTrue(states["binary-result"]["errMsg"])
        self.assertNotIn("fileId",states["binary-result"])
        self.stop()
        (self.root/"ready.json").unlink()
        self.server,self.ready=start_server(self.root,self.helper,self.api)
        self.ticket=self.login(SOFTWARE,VERSION)["data"]["ticket"]
        self.receiver.login()
        self.assertEqual(self.control("POST","/exchange/getDownloadStatus",ids),final)
        packages=self.receiver.call("GET","/exchange/searchAllPackageList?current=1&size=20")
        self.assertEqual(packages["total"],1)
        resources=self.receiver.call("GET","/exchange/getResourceListBySynergistic?current=1&size=20&packageId="
                                     +packages["records"][0]["id"])
        self.assertEqual([r["id"] for r in resources["records"]],["result"])
        self.assertEqual(self.receiver.call("GET","/exchange/downloadFile/"+f,raw=True),payload)
        _,headers,raw=request(self.api,"GET",PREFIX+"/exchange/downloadFile/"+task,headers={"Ticket":self.receiver.ticket})
        self.assertNotIn("Content-Disposition",headers)
        self.assertEqual(json.loads(raw)["code"],1)

    def test_matrix_receiver_and_direction_limits(self):
        expected={g["code"] for g in GROUPS if g["kind"]=="dataset" and g["upload"] in ("JSON","原始 LAS","原始 SEG-Y")}
        submitted=[]
        by_resource={}
        for seed in group_resources():
            fid=self.multipart("/exchange/uploadFile",[("fileContent",seed["fileName"],seed["content"])])
            rid="received-"+seed["typeCode"]
            row={k:seed[k] for k in ("bo","bot","typeId","resourceName")}
            row.update(resourceId=rid,fileIds=fid)
            if seed["typeCode"] in expected:
                submitted.append(row)
                by_resource[rid]=seed
            else:
                self.control("POST","/exchange/saveResourceList",{"resourceList":[row]},ok=False)
        for unknown in ("sim-vdb-504","sim-drilling-basics","sim-facies-evidence","sim-exchange-metadata"):
            self.control("POST","/exchange/saveResourceList",
                         {"resourceList":[{**submitted[0],"typeId":unknown}]},ok=False)
        self.assertEqual(len(by_resource),19)
        with self.assertRaises((json.JSONDecodeError,http.client.IncompleteRead)):
            self.control("POST","/exchange/saveResourceList",{"resourceList":submitted,"receivers":["sim-reader"]})
        with closing(sqlite3.connect(self.root/"platform"/"simulator.sqlite")) as db:
            ids=[r[0] for r in db.execute("SELECT id FROM logs WHERE direction='up'")]
        self.assertEqual(len(ids),19)
        for step in ("WAIT","PROCESS","SUCCESS"):
            status=self.control("POST","/exchange/getDownloadStatus",ids)
            self.assertEqual([(r["resourceId"],r.get("errMsg")) for r in status if r["statusCode"]!=step],[])
        packages=self.receiver.call("GET","/exchange/searchAllPackageList?current=1&size=30&software="+SOFTWARE)
        self.assertEqual(packages["total"],1)
        rows=self.receiver.call("GET","/exchange/getResourceListBySynergistic?current=1&size=30&packageId="
                                +packages["records"][0]["id"])
        self.assertCountEqual([r["id"] for r in rows["records"]],by_resource)
        for row in rows["records"]:
            reference=by_resource[row["id"]]
            with self.subTest(group=row["typeCode"]):
                self.assertEqual((row["typeCode"],row["bo"],row["bot"]),
                                 (reference["typeCode"],reference["bo"],reference["bot"]))
                source=self.receiver.call("GET","/exchange/downloadFile/"+row["vdbFileId"],raw=True)
                self.assertEqual(hashlib.sha256(source).hexdigest(),reference["sha256"])
                if reference["dataType"]=="json":
                    self.assertEqual(json.loads(source),json.loads(reference["content"]))

    def test_conversion_errors_and_receiver_roundtrip(self):
        seeds=seed_resources()[:3]
        cases=[(s,s["content"],"") for s in seeds]
        strata=json.loads(seeds[0]["content"])
        strata[0].pop("Latitude")
        cases.extend([
            (seeds[0],json.dumps(strata).encode(),"ItemValueNUllError"),
            (seeds[0],b'[{"Well_Name":}',"SoftFileParseError"),
            (seeds[1],b"plain text","SoftDataFormatError"),
            (seeds[2],seeds[2]["content"][:-1],"SoftFileParseError"),
            (seeds[2],b"not SEG-Y","SoftFileParseError"),
        ])
        matrix={s["typeCode"]:s for s in group_resources()}
        # A02 precision, typed integers, case-sensitive fields, required fields
        # and the local registered date pattern are independent contract gates.
        for code,changes,error in [
            ("VDB_8",{"Porosity":17.25},"SoftDataFormatError"),
            ("VDB_1",{"Spud_Date":"2021-02-29"},"SoftDataFormatError"),
            ("VDB_4",{"incl":1.0},"SoftDataFormatError"),
            ("VDB_7",{"Coring_Times":True},"SoftDataFormatError"),
            ("VDB_303",{"Index":1.25},"SoftDataFormatError"),
            ("VDB_17",{"Facies_Name":None},"ItemValueNUllError"),
        ]:
            seed=matrix[code]
            records=json.loads(seed["content"])
            records[0].update(changes)
            cases.append((seed,json.dumps(records).encode(),error))
        submitted=[]
        expected={}
        accepted_originals={}
        for n,(seed,payload,error) in enumerate(cases,1):
            rid="roundtrip-"+str(n)
            fid=self.multipart("/exchange/uploadFile",[("fileContent",seed["fileName"],payload)])
            submitted.append({**{k:seed[k] for k in ("bo","bot","resourceName","typeId")},"resourceId":rid,"fileIds":fid})
            expected[rid]=error
            if not error:
                accepted_originals[rid]=seed
        # An incomplete file store produces a documented download failure; this
        # tests persisted storage damage separately from a valid source file.
        damaged=self.multipart("/exchange/uploadFile",[("fileContent","damaged.json",b"storage-failure-subject")])
        with closing(sqlite3.connect(self.root/"platform"/"simulator.sqlite")) as db:
            sha=db.execute("SELECT sha FROM files WHERE id=?",(damaged,)).fetchone()[0]
        (self.root/"platform"/"blobs"/sha).unlink()
        submitted.append({**submitted[0],"resourceId":"missing-blob","fileIds":damaged})
        expected["missing-blob"]="DataFileDownloadError"
        with self.assertRaises((json.JSONDecodeError,http.client.IncompleteRead)):
            self.control("POST","/exchange/saveResourceList",{"resourceList":submitted,"receivers":["sim-reader"]})
        with closing(sqlite3.connect(self.root/"platform"/"simulator.sqlite")) as db:
            ids=[r[0] for r in db.execute("SELECT id FROM logs WHERE direction='up'")]
        self.assertEqual(len(ids),len(expected))
        for stage in ("WAIT","PROCESS"):
            self.assertEqual({r["statusCode"] for r in self.control("POST","/exchange/getDownloadStatus",ids)},{stage})
        rows=self.control("POST","/exchange/getDownloadStatus",ids)
        self.assertEqual({r["resourceId"] for r in rows},set(expected))
        for row in rows:
            error=expected[row["resourceId"]]
            if error:
                self.assertEqual(row["statusCode"],"FAIL")
                self.assertEqual(row["errorType"],error)
                self.assertTrue(row["errMsg"])
                self.assertNotIn("fileId",row)
            else:
                self.assertEqual(row["statusCode"],"SUCCESS")
                self.assertTrue(row["fileId"])

        # Resolve §4.12 file IDs entirely from the receiving platform's own
        # §4.16–4.18 session and catalog, independent of the upload/log IDs.
        self.receiver.login()
        packages=self.receiver.call("GET","/exchange/searchAllPackageList?current=1&size=20&software="+SOFTWARE)
        self.assertEqual(packages["total"],1)
        resources=self.receiver.call("GET","/exchange/getResourceListBySynergistic?current=1&size=20&packageId="
                                     +packages["records"][0]["id"])
        self.assertCountEqual([item["id"] for item in resources["records"]],accepted_originals)
        self.assertCountEqual([item["typeCode"] for item in resources["records"]],["VDB_3","VDB_5","VDB_2067"])
        for item in resources["records"]:
            seed=accepted_originals[item["id"]]
            with self.subTest(received=seed["fileName"]):
                self.assertEqual((item["typeCode"],item["bo"],item["bot"]),(seed["typeCode"],seed["bo"],seed["bot"]))
                data=self.receiver.call("GET","/exchange/downloadFile/"+item["vdbFileId"],raw=True)
                self.assertEqual(hashlib.sha256(data).hexdigest(),seed["sha256"])
                self.assertEqual(data,seed["content"])
                if seed["typeCode"]=="VDB_5":
                    lines=data.decode("ascii").splitlines()
                    fields=dict(line.split(":",1)[0].strip().split(None,1) for line in lines
                                if line.startswith(("UWI.","STRT.","STEP.","NULL.")))
                    self.assertEqual((fields["UWI."],float(fields["STRT.FT"]),float(fields["STEP.FT"])),
                                     ("SYN-UWI-01",-1.0,1.0))
                    self.assertTrue(any(line.startswith("GR.API ") for line in lines))
                    null=float(fields["NULL."])
                    samples=[tuple(map(float,line.split())) for line in lines[lines.index("~ASCII")+1:]]
                    self.assertEqual(null,-999.25)
                    self.assertEqual([(depth,None if gr==null else gr) for depth,gr in samples],
                                     [(-1.0,None),(0.0,-999.0),(1.0,45.5)])
                elif seed["typeCode"]=="VDB_2067":
                    self.assertIn(b"EPSG:32650",data[:3200])
                    interval,_,count,_,encoding=struct.unpack_from(">5H",data,3216)
                    self.assertEqual((interval,count,encoding),(2000,4,5))
                    self.assertEqual(struct.unpack_from(">H",data,3500)[0],0x100)
                    stride=240+4*count
                    self.assertEqual(len(data),3600+4*stride)
                    for sequence,(inline,crossline) in enumerate(((10,20),(10,21),(11,20),(11,21)),1):
                        header=3600+(sequence-1)*stride
                        self.assertEqual(struct.unpack_from(">4i",data,header+180),
                                         (500000+25*(crossline-20),3319000+25*(inline-10),inline,crossline))
                        self.assertEqual(struct.unpack_from(">2H",data,header+114),(count,interval))
                        self.assertEqual(struct.unpack_from(">4f",data,header+240),(-sequence,0,sequence+.25,sequence+.5))


if __name__=="__main__":
    unittest.main()
