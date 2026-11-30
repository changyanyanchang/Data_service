"""Compare a controlled VDB catalogue, a previous review, and two survey workbooks.

Optional offline tool. Install openpyxl in the review environment. It reads but
never modifies the originals. Keep the generated review outside the source tree.
"""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
import re

from openpyxl import load_workbook


# These two surveys were reviewed as proposals. A new edition must be examined
# before using its assertions about authority, not silently classified as a draft.
REVIEWED_SURVEYS = {
    "draft": "7ccbd0f375bbb2424d63a3983b57986115fe9aa4b12d10a8fc80f79c302b2363",
    "inventory": "23cd5da3946aab002eb7b37a1511775a50a9d089ebc697b674a06da56a99d38d",
}


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def write_csv(directory, name, records):
    if not records:
        raise ValueError("No records for " + name)
    with (directory / name).open("w", encoding="utf-8-sig", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)


def cells(path):
    book = load_workbook(path, read_only=True, data_only=False)
    try:
        result = {}
        for sheet in book:
            # The vendor's A02 reports A1:A1 on sheets containing many rows.
            sheet.reset_dimensions()
            result[sheet.title] = {
                i: {n: str(value).strip() for n, value in enumerate(row, 1) if value is not None and str(value).strip()}
                for i, row in enumerate(sheet.values, 1) if any(value is not None and str(value).strip() for value in row)
            }
        return result
    finally:
        book.close()


def header(text):
    return re.sub(r"[\s（）()]", "", text)


def project_rows(sheet, first, last):
    group = ""
    result = {}
    for i in range(first, last + 1):
        row = sheet.get(i, {})
        if row.get(3):
            group = row[3]
        if not group or not row.get(6):
            raise ValueError(f"Missing project group or field at F{i}")
        result[i] = {"group": group, "label": row[6], "wire": row.get(12, ""),
                     "类型": row.get(16, ""), "小数位": row.get(18, ""), "单位": row.get(19, ""),
                     "必填": row.get(21, "")}
    return result


def extract_software_fields(inventory):
    result = []
    for title, rows in inventory.items():
        for i, row in rows.items():
            columns = {header(v): k for k, v in row.items()}
            ch = next((v for k, v in columns.items() if k.startswith("数据项中文名称")), None)
            cn = next((v for k, v in columns.items() if k.startswith("VDB标准对应中文")), None)
            en = next((v for k, v in columns.items() if k.startswith("VDB标准英文代码")), None)
            if not ch or not en:
                continue
            for index, data in rows.items():
                if index <= i or not data.get(ch) or data.get(en) in ("", None, "待确认", "无", "—"):
                    continue
                result.append((title, index, data[ch], data.get(cn, ""), data[en]))
            break
    return result


def split_codes(value):
    return {s.strip() for s in re.split(r"[/／,，;；\n]", value)
            if re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", s.strip())}


def draft_matches(field, draft):
    # Explicitly distinguish ambiguous or cross-group textual clues from an identity.
    candidates = []
    for i, previous in draft.items():
        same_label = previous["label"] == field["label"]
        same_model = bool(split_codes(previous["wire"]) & split_codes(field["wire"]))
        if not (same_label or same_model):
            continue
        if previous["group"] == field["group"] and same_label:
            rank = 3
        elif previous["group"] == field["group"] and same_model:
            rank = 2
        elif same_label:
            rank = 1
        else:
            continue
        candidates.append((rank, i))
    rank = max((score for score, _ in candidates), default=0)
    return rank, [i for score, i in candidates if score == rank]


def verify_originals(a01, a02, fields, standards):
    # Cell-level checks catch accidentally mixing an older review with revised sources.
    for i, field in fields.items():
        if a01[i]["label"] != field["项目项"] or a01[i]["group"] != field["数据组"]:
            raise ValueError(f"A01 row {i} does not agree with the previous review")
    for field in standards:
        match = re.fullmatch(r"(.+)!C(\d+)", field["A02字段位置"])
        if not match:
            raise ValueError("Invalid A02 coordinate: " + field["A02字段位置"])
        sheet = a02[match[1]]
        row = sheet[int(match[2])]
        if row.get(3) != field["键名"]:
            raise ValueError("A02 mismatch at " + field["A02字段位置"])
        cols = {name: i for i, name in sheet[2].items()}
        required = "必填约束" if "必填约束" in cols else "约束"
        for source, target in (("数据类型", "类型"), ("小数位数", "小数位"), ("单位", "单位"), (required, "标准约束")):
            if row.get(cols[source], "") != field[target]:
                raise ValueError("A02 rule mismatch at " + field["A02字段位置"] + ": " + target)


def local_policy(question, row, standard):
    if row == 85:
        return "待标准确认", "时深关系的必填格与 MD/TVDSS 二选一备注并存，保留各自起算面；请模型方明确缺值策略。"
    if row == 165:
        return "本地处理明确，现场待确认", "A02 描述正整数组号；A01 三方向未确认。保存本地图件标记，待双方确认文件及分组约定。"
    if question.startswith("项目表未写完整触发条件") or question == "项目表标注待确认。":
        required = [item["键名"] for item in standard if item["标准约束"] == "必填"]
        if required:
            return "文件规则已定，项目条件待确认", "该组文件已登记时，A02 明确要求 " + "、".join(required) + "；项目条件仍待确认。"
        return "待项目确认", "保留项目条件或未定标记；已登记模型可显式指定 requiredWireCodes。"
    if "A02 井分层!H7/I7" in question:
        return "文件规则已定，项目条件待确认", "文件按必填和 A02 所列层位级别校验。"
    if "三个字段的文件类型" in question:
        return "待标准确认", "字段类型为空；可保留原件，非空值进入待核。"
    if "日期编码布局" in question:
        return "本地处理明确，现场待确认", "仅使用登记的 datePattern 并校验有效日历日期。"
    if any(part in question for part in ("方向的传输格式", "独立登记编码", "无独立 VDB 编码", "三个文件格式")):
        return "待平台登记", "按 A01 独立判断收、推、发方向，未确定方向不开放。"
    if row in (45, 46):
        return "本地处理明确，现场待确认", "仅在登记井口参考、归属及兼容坐标成立时派生，缺条件则保留原值。"
    if row in (137, 138):
        return "本地处理明确，现场待确认", "按 A02 保存测线字符串及前导零，禁止未经登记的整数化。"
    if row == 142:
        return "待标准确认", "A01/A02 深度域单位冲突，保留原数值，禁止从毫秒换算为米。"
    return "待业务或平台确认", "执行已登记的字段规则；保留原件与来源，缺失的映射、字典或语义保持待核。"


def review(args):
    sources = {k: getattr(args, k) for k in ("project", "standard", "draft", "inventory")}
    digests = {k: hashlib.sha256(path.read_bytes()).hexdigest() for k, path in sources.items()}
    if any(digests[k] != digest for k, digest in REVIEWED_SURVEYS.items()):
        raise ValueError("Survey edition changed; re-assess its scope and approval status")
    # A published SDK and its previous decisions refer to these specific two controlled editions.
    version = (Path(__file__).resolve().parents[1] / "include/paleo_data/vdb_field_catalog.h").read_text(encoding="utf-8")
    if any(digests[k][:12] not in version for k in ("project", "standard")):
        raise ValueError("Source edition differs from the installed SDK catalogue; review its baseline first")
    books = {k: cells(path) for k, path in sources.items()}
    title = "Data_service（数据底座）"
    a01 = project_rows(books["project"][title], 4, 181)
    draft = project_rows(books["draft"][title], 6, max(books["draft"][title]))
    instructions = books["draft"]["填报说明"]
    if instructions[2].get(2) != "待与 VDB 方联调" or "首轮业务建议" not in instructions[4].get(2, ""):
        raise ValueError("Draft status changed; verify its authority before assigning survey-only conclusions")
    fields = {int(r["A01行"]): r for r in read_csv(args.baseline / "逐项原表规则核查.csv")}
    standards = read_csv(args.baseline / "相关模型字段原表位置.csv")
    previous = read_csv(args.baseline / "规则与方向待确认.csv")
    if len(previous) != 101 or set(fields) != set(a01):
        raise ValueError("Expected all 178 field records and 101 baseline questions for this edition")
    verify_originals(a01, books["standard"], fields, standards)
    standards_by_ref = {s["A02字段位置"]: s for s in standards}
    survey = extract_software_fields(books["inventory"])
    if not survey:
        raise ValueError("Did not recognize any software field template in the inventory")
    crosswalk, field_by_row, links, draft_to_a01 = [], {}, [], defaultdict(list)
    for i, field in a01.items():
        rank, matches = draft_matches(field, draft)
        info = fields[i]
        for j in matches:
            draft_to_a01[j].append(i)
        literal_keys = split_codes(field["wire"])
        example_count = 0
        for sheet, j, ch, cn, en in survey:
            by_code = bool(split_codes(en) & literal_keys)
            by_label = field["label"] in (ch, cn)
            if not (by_code or by_label):
                continue
            example_count += 1
            links.append({"A01行": i, "A01组": field["group"], "A01字段": field["label"], "其他软件页": sheet,
                          "行": j, "其他软件项": ch, "其他软件标准中文": cn, "其他软件标准码": en,
                          "匹配": "同项同码" if by_code and by_label else "同项异码" if by_label else "同码其他名称",
                          "用途": "同名或同码候选；不能继承其他软件的必填、权限、单位或转换"})
        earlier = draft[matches[0]] if rank == 3 and len(matches) == 1 else {}
        changes = [f"{k}: {earlier[k] or '空'} → {field[k] or '空'}" for k in ("wire", "类型", "小数位", "单位", "必填")
                   if earlier and earlier[k] != field[k]]
        row = {"A01行": i, "组": field["group"], "字段": field["label"], "A01标准码": field["wire"],
               "A02坐标": info["A02字段位置"], "A02规则": info["文件约束"], "A01必填": info["项目必填性"],
               "草案候选行": ",".join(map(str, matches)),
               "同组同项唯一匹配变化（草案→A01）": "；".join(changes) or ("所比5列相同" if earlier else "未作同一字段结论"),
               "匹配依据": {3:"同组同项",2:"同组同码",1:"跨组同项，仅线索",0:"无同组码或同项"}[rank],
               "其他软件参考行数": example_count}
        field_by_row[i] = row
        crosswalk.append(row)
    draft_index = [{"草案行": i, "组": v["group"], "项": v["label"], "草案码": v["wire"],
                    "A01候选行": ",".join(map(str, draft_to_a01[i]))} for i, v in draft.items()]
    decisions = []
    for n, r in enumerate(previous, 1):
        cell = re.fullmatch(r"A01 (?:第(\d+)行|[A-Z]+(\d+)(?::[A-Z]+\d+)?)", r["原件位置"])
        i = int(cell[1] or cell[2]) if cell else 0
        field = field_by_row.get(i, {})
        reference = field.get("A02坐标", "")
        related = [standards_by_ref[key] for key in reference.split(" / ") if key in standards_by_ref]
        status, rule = local_policy(r["待明确的问题"], i, related)
        decisions.append({"原问题序号": n, **r, "A02文件规则位置": reference or (r["原件位置"] if not i else ""),
                          "草案候选行": field.get("草案候选行",""), "其他软件参考行数": field.get("其他软件参考行数",""),
                          "本轮判定": status, "适用处理": rule,
                          "可据新增材料关闭原问题": "否；两表均非本软件的正式批准登记"})
    sheets = [{"输入": role, "页名": name, "实际非空行数": len(rows), "文件SHA256": digests[role]}
              for role, book in books.items() for name, rows in book.items()]
    out = args.output
    out.mkdir(parents=True, exist_ok=False)
    for name, records in (("工作簿页清单.csv", sheets), ("178项对照.csv", crosswalk),
                          ("草案逐项对照.csv", draft_index), ("其他软件候选位置.csv", links),
                          ("101条逐项判定.csv", decisions)):
        write_csv(out, name, records)
    summary = {"files": digests, "sheets": {k:len(v) for k,v in books.items()}, "projectFields":len(fields),
               "draftFields":len(draft), "softwareFieldRows":len(survey), "questionsReviewed":len(decisions),
               "questionsClosedByNewContracts":0, "assessment":dict(Counter(d["本轮判定"] for d in decisions))}
    (out / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("project", "standard", "draft", "inventory", "baseline", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    review(parser.parse_args())
