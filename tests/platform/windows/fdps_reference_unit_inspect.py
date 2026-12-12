"""用第 22、27 关原版活动档记录战场单位资料、全图和回场时的行动状态。"""
from hashlib import sha256

from PIL import Image

from fdps.index_inputs import iter_resources
from fdps_dosbox_recording import read_field_snapshot
from fdps_record_field_items import directions
from fdps_reference_cel import cel_frame


def map_at(collect, evidence, label, inventory):
    # 色带、人物和地形栏都可能变化。从该位置的真机序列取稳定的地图像素。
    frames = collect(label, None, 1.5, lambda frame: not inventory(frame))
    samples = None
    for path in frames.values():
        with Image.open(evidence / path) as image:
            screen = image.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
        if samples is None:
            samples = {(x, y): screen.getpixel((x, y))
                       for x in range(7, 314, 13) for y in range(8, 190, 17)}
        else:
            samples = {p: rgb for p, rgb in samples.items() if screen.getpixel(p) == rgb}
    assert len(samples) >= 100 and len(set(samples.values())) >= 10
    return lambda frame: all(frame.getpixel(p) == rgb for p, rgb in samples.items())


def record_exclusions(controls, collect, press, install, evidence, report, rpc, inventory):
    def snapshot(name):
        return read_field_snapshot(rpc, install, controls.artifacts, name, 22, 43, item_result=True)

    units, state = snapshot("field-before-exclusions")
    assert state["cursor"] == [11, 14] and state["turn"] == 1
    exclusions = report["exclusions"] = []
    for index in (21, 24, 26, 31):
        row = units[80*index:80*(index+1)]
        cell, icon = list(row[:2]), row[7]
        assert not row[5] & 1 and row[6] == 1
        press(*directions(state["cursor"], cell))
        before, state = snapshot(f"icon-{icon}-before")
        assert before == units and state["cursor"] == cell
        field = map_at(collect, evidence, f"icon-{icon}-field", inventory)
        keys = ["F2", "HOME", "ENTER", "SPACE"]
        for key in keys:
            collect(f"icon-{icon}-{key.lower()}", key, 1.5, field)
        after, restored = snapshot(f"icon-{icon}-after")
        assert after == units and all(restored[k] == state[k] for k in ("cursor", "camera", "turn", "map_state", "result"))
        exclusions.append(dict(icon=icon, index=index, cell=cell, camera=state["camera"], keys=keys,
                               actors_sha256=sha256(after).hexdigest()))
    assert {p["icon"] for p in exclusions} == {36, 37, 38, 39}
    report["rpc"] = rpc.record


def record_overview(controls, collect, press, install, evidence, report, rpc, palette, inventory):
    def snapshot(name):
        return read_field_snapshot(rpc, install, controls.artifacts, name, 22, 43, item_result=True)

    units, state = snapshot("field-before-overview")
    assert state["map_size"] == [33, 25] and state["cursor"] == [11, 14]
    colors = [tuple(c << 2 | c >> 4 for c in palette[3*i:3*i+3]) for i in range(256)]
    width, height = state["map_size"]
    profiles = report["overviews"] = []
    for name, cell, key, pulse in (("empty", [11, 14], "SPACE", 20), ("ally", [11, 15], "TAB", 20),
                                   ("escape", [11, 15], "ESC", None)):
        press(*directions(state["cursor"], cell))
        before, state = snapshot(name + "-before")
        assert before == units and state["cursor"] == cell
        field = map_at(collect, evidence, name+"-field", inventory)
        points = {}
        for start in range(0, len(units), 80):
            row = units[start:start+80]
            if not row[5] & 1:
                points[tuple(row[:2])] = (40, 180, 214)[row[6]]
        assert (tuple(cell) in points) == (name != "empty")
        points[tuple(cell)] = 130
        def marker_phase(frame):
            for phase in range(8):
                if all(frame.getpixel((160-2*width+4*x, 100-2*height+4*y)) == colors[color+phase]
                       for (x,y), color in points.items()):
                    return phase
            return None
        views = collect(name+"-map", "F1", 3, lambda f: marker_phase(f) is not None, motion=True)
        markers = {}
        for digest, path in views.items():
            with Image.open(evidence / path) as image:
                phase = marker_phase(image.convert("RGB").resize((320, 200), Image.Resampling.NEAREST))
            markers[str(phase)] = digest
        assert len(markers) == 8
        # Esc 在收图结束时仍按住可以选到下一名友军，先以相同镜头的地形和地形栏确认回场。
        if name == "escape":
            before_file = next(iter(report["captures"][name+"-field"]["frames"]))
            with Image.open(controls.artifacts/(name+"-field-series")/before_file["file"]) as image:
                screen = image.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
                patches = [((8,8,68,40), screen.crop((8,8,68,40)).tobytes()),
                           ((5,142,46,154), screen.crop((5,142,46,154)).tobytes())]
            field = lambda screen: all(screen.crop(box).tobytes() == rgb for box, rgb in patches)
        collect(name+"-return", key, 2, field, motion=True, pulse_ms=pulse)
        after, restored = snapshot(name+"-after")
        assert after == units and all(restored[k] == state[k] for k in ("camera", "turn", "map_state", "result"))
        assert restored["cursor"] == ([13,16] if name == "escape" else cell)
        profiles.append(dict(name=name, cell=cell, camera=state["camera"], key=key, pulse_ms=pulse, markers=markers,
                             return_cell=restored["cursor"], actors_sha256=sha256(units).hexdigest()))
        state = restored
    report["rpc"] = rpc.record


def record_inspections(controls, collect, press, install, evidence, report, rpc, palette, inventory):
    faces = (install / "FACE.CEL").read_bytes()
    command = dict(iter_resources(install / "MISC.VFS", ".CEL"))["MISC.VFS/COMMAND.CEL"]

    def art(archive, index, x, y, stride):
        sprite = cel_frame(archive, index)
        points = []
        for dy in range(0, sprite.height, stride):
            for dx in range(0, sprite.width, stride):
                color = sprite.getpixel((dx, dy))
                if 16 <= color < 224:
                    rgb = tuple(c << 2 | c >> 4 for c in palette[3*color:3*color+3])
                    points.append(((x+dx, y+dy), rgb))
        assert len(points) >= 4
        return lambda frame: all(frame.getpixel(xy) == rgb for xy, rgb in points)

    def snapshot(label):
        return read_field_snapshot(rpc, install, controls.artifacts, label, 27, 52, item_result=True)

    units, state = snapshot("field-before-inspect")
    assert state["cursor"] == [10, 18] and all(list(units[i:i+2]) != state["cursor"] for i in range(0, len(units), 80))
    initial_map = map_at(collect, evidence, "empty-before", inventory)
    collect("empty-f2", "F2", 1.5, initial_map)
    assert snapshot("empty-after")[0] == units
    spell_icons = [art(command, 32, 155, 56 + 17*i, 2) for i in range(8)]
    profiles = report["inspections"] = []
    for name, index, key in (("ally", 3, "F2"), ("home", 10, "HOME"), ("enemy", 14, "ENTER"),
                             ("locked", 8, "SPACE"), ("acted", 10, "ENTER")):
        actor = units[80*index:80*(index+1)]
        cell = list(actor[:2])
        press(*directions(state["cursor"], cell))
        if name == "acted":
            # 先令可行动的友军原地待机，再用确认键查看，本次行动计入原版数据。
            press("ENTER", "ENTER", "DOWN", "ENTER")
            collect("spent-turn", None, 3, lambda frame: not inventory(frame))
        before, state = snapshot(name + "-before")
        assert state["cursor"] == cell and state["turn"] == 3
        if name == "acted":
            assert before[:80*index] == units[:80*index] and before[80*(index+1):] == units[80*(index+1):]
            assert not actor[5] & 128 and before[80*index+5] & 128
        else:
            assert before == units
        assert (name == "enemy") == (actor[6] != 2) and (name == "locked") == bool(actor[38])
        field = map_at(collect, evidence, name + "-field", inventory)
        face = art(faces, actor[7], 19, 4, 7)
        def on_page(frame):
            return inventory(frame) and face(frame)
        collect(name + "-items", key, 2, lambda screen: on_page(screen) and not spell_icons[0](screen))
        learned = sum(value.bit_count() for value in actor[26:31])
        for page, start in enumerate(range(0, learned, 8), 1):
            rows = min(8, learned - start)
            collect(f"{name}-spells-{page}", "RIGHT", 2, lambda screen:
                    on_page(screen) and all(check(screen) == (i < rows) for i, check in enumerate(spell_icons)))
        collect(name + "-return", "ESC", 2, field)
        after, restored = snapshot(name + "-after")
        assert after == before and all(restored[k] == state[k] for k in ("cursor", "camera", "turn", "map_state", "result"))
        profiles.append(dict(name=name, index=index, key=key, cell=cell, camera=state["camera"], spells=learned,
                             flags=before[80*index+5], side=actor[6], action_lock=actor[38], actors_sha256=sha256(after).hexdigest()))
        units, state = after, restored
    report["rpc"] = rpc.record
