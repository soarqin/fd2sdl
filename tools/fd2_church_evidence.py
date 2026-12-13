"""教会转职按原档案的成长上下限识别实际提示，先建模再读取酒店存档。"""
import fd2_g3_prepare_oracle as oracle
import fd2_g3_prepare_pages as pages

CASES = ("p3-revive-insufficient", "p3-revive", "p4-promote-normal", "p4-promote-special90")
CANCEL_CASES = {"p3-revive-cancel": "p3-revive", "p4-promote-cancel": "p4-promote-special90"}


def prepare_service(root, name):
    """保留已经归档的成功路线。取消路线复用候选，独立判定取消后再进店和存档。"""
    import run_g3_prepare_check as service
    base = CANCEL_CASES.get(name, name)
    p = service.prepare(root, base)
    if name == base:
        service.finalize_ready_waits(p, name)
        return p
    kind = p["manifest"]["parameters"]["kind"]
    source = p["steps"]
    index = {s["name"]: i for i, s in enumerate(source) if "name" in s}
    ask = kind+"-confirm"
    first = source[index[ask]]
    prefix = source[:index[ask]+1]
    tail = source[index["town-after-service"]:]
    checks = p["checks"]

    def repeat(key, suffix, button=None):
        step = dict(source[index[key]], name=key+suffix)
        if button is not None:
            step["key"] = button
        checks[step["name"]] = checks[key]
        return step

    # 0x2a43e 和 0x2aa00 的确认页，右键选「否」，确定后回到首次提示。
    notice = pages.notice(p["assets"], first["fragment"], selector=4,
                          dynamic=first["dynamic"], value=first["value"])
    buttons = service.RoundOracle(p["field_assets"], (0, 0))

    def refused(frame):
        words, choice = pages.notice_match(frame, notice), buttons.buttons(frame, 1)
        if words and choice:
            return dict(kind="prepare_confirmation", notice=words, buttons=choice, selected=1)
        return None

    checks[ask+"-no"] = refused, checks[ask][1]
    steps = prefix + [dict(first, name=ask+"-no", selected=1, key="RIGHT")]
    for suffix, key in (("-after-no", "ENTER"), ("-after-esc", "ESC")):
        steps += [repeat(kind+"-prompt", suffix, key), repeat(kind+"-candidates", suffix)]
        if suffix == "-after-no":
            steps.append(repeat(ask, "-again"))
    steps += [repeat("service-returned", "-cancel", "ESC"),
              repeat("town-after-service", "-exit"), repeat("service-greeting", "-again")]
    for row in source[index["service-greeting"]+1:index[kind+"-candidates"]+1]:
        steps.append(repeat(row["name"], "-reenter"))
    steps += [repeat("service-returned", "-again", "ESC"), *tail]
    # 业务状态不变。酒店实际写盘后仍须重读文件并核对全档。
    checks["hotel-slot0-after-save"] = checks["hotel-slot0"]
    p.update(after=p["before"], steps=steps)
    p["manifest"].update(scenario=name, source_case=base,
                         expected_state_roster_sha256=oracle.digest(p["before"]["roster"]),
                         expected_action=dict(outcome="cancelled", business_write_trace=[]))
    music = p["music_declaration"]
    music["tracks"] = [t for t in music["tracks"] if t["id"] not in (16, 17)]
    return p


def growth_choices(prepared):
    manifest = prepared["manifest"]
    if manifest["scenario"] in CANCEL_CASES or not manifest["scenario"].startswith("p4-"):
        return {}
    target = oracle.record(prepared["after"], manifest["parameters"]["raw"])[7]
    table = prepared["tables"]["growth"][target * 11:(target + 1) * 11]
    choices = {}
    for i in range(5):
        low, high = table[i * 2:i * 2 + 2]
        if high:
            choices[490 + i] = (low, high)
    return choices


def observed_gains(choices, points):
    values = [0] * 5
    hits = [p for p in points if p["name"] in {f"promotion-growth-{i}" for i in range(490, 495)}]
    if [p["name"] for p in hits] != [f"promotion-growth-{i}" for i in choices]:
        raise ValueError("转职成长提示缺项、重复或错序")
    for fragment, hit in zip(choices, hits):
        low, high = choices[fragment]
        value = hit["value"]
        if (hit["fragment"] != fragment or hit["kind"] != "prepare_notice" or
                type(value) is not int or not low <= value <= high):
            raise ValueError("转职成长提示与原表不同")
        values[fragment - 490] = value
    return values


def match_gain(frame, variants):
    hits = [hit for variant in variants if (hit := pages.notice_match(frame, variant))]
    if len(hits) > 1:
        raise ValueError("转职成长字形匹配不唯一")
    return hits[0] if hits else None


def bind_growth(prepared, record):
    choices = growth_choices(prepared)
    if not choices:
        return
    # 旧夹具的最大成长只用于确定目标职业和提示行，不能当成本次随机结果。
    manifest = prepared["manifest"]
    manifest["upper_bound_example"] = {k: manifest.pop(k) for k in (
        "expected_state_roster_sha256", "expected_action")}
    prepared["after"] = None
    hits = []

    def bind(step, variants):
        name = step["name"]
        _, options = prepared["checks"][name]

        def check(frame):
            hit = match_gain(frame, variants)
            if hit:
                hits.append(dict(name=name, **hit))
                if len(hits) == len(choices):
                    values = observed_gains(choices, hits)
                    after, action = oracle.model_action(prepared["before"], manifest["parameters"],
                                                        prepared["tables"], gains=values)
                    prepared["after"] = after
                    record.update(gains=values, expected_action=action,
                                  expected_state_roster_sha256=oracle.digest(after["roster"]))
            return hit
        prepared["checks"][name] = check, options

    for step in prepared["steps"]:
        fragment = step.get("fragment")
        if fragment in choices:
            low, high = choices[fragment]
            step.pop("value")
            step["allowed_range"] = [low, high]
            bind(step, [pages.notice(prepared["assets"], fragment, selector=4,
                                     value=v, xy=tuple(step["origin"]), portrait=step["portrait"])
                        for v in range(low, high + 1)])
