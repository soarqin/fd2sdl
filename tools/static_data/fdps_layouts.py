"""FDPSSDL 具名冷表。光盘、安装归档和活动快照仍由游戏读取。"""

STRUCT_TYPES = {
    "fdps_terrain_modifier": ("int32_t", "int32_t"),
    "fdps_cursor_offset": ("int8_t", "int8_t"),
    "fdps_terrain_source": ("uint8_t",) * 3 + ("uint32_t",) * 3,
    "fdps_cutscene": ("resource_name",) * 3,
    "fdps_victory_script": ("uint8_t", "resource_name"),
    "fdps_opening_condition": ("uint8_t", "uint8_t", "uint8_t", "uint16_t"),
    "fdps_field_turn_sequence": ("uint8_t",) * 8,
    "fdps_field_turn_script": ("uint8_t",) * 7,
    "fdps_field_turn_followup": ("uint8_t",) * 12,
    "fdps_field_turn_step": ("uint8_t",) * 12,
    "fdps_field_arrival_sequence": ("uint8_t",) * 15 + ("uint32_t",),
    "fdps_field_arrival_strategy": ("uint8_t",) * 10,
    "fdps_field_arrival_script": ("uint8_t",) * 10,
    "fdps_field_arrival_departure": ("uint8_t",) * 13,
    "fdps_field_landing": ("uint8_t",) * 12 + ("uint16_t",),
    "fdps_field_landing_step": ("uint8_t", "uint16_t", "uint8_t", "uint8_t"),
}


def validate_flow(document, entries=None):
    # 即时事件和胜负查询均在本次调用内结束，镜头及增援分别只有一个提交点。
    query = {"count_at_least", "absent", "enemies_remain", "victory_latched", "has_item", "result"}
    domains = {
        "field_turn": {"turn": {"turn_is", "release", "spawn_by_turn", "focus", "end"}},
        "campaign": {"outcome": query, "bad_ending": query,
                     "prepare": {"bad_ending", "remove_item", "learn_spell", "sync_roster", "end"}},
    }
    domain = document["domain"]
    if domain not in domains:
        raise ValueError(f"unknown FDPS flow domain: {domain}")
    if entries is None:
        flows = {flow["id"]: flow for flow in document["flows"]}
        entries = {**flows, **{alias: flows[target] for alias, target in document.get("bindings", {}).items()}}
    for identity, flow in entries.items():
        kind, _, index = identity.partition(".")
        limit = 254 if domain == "field_turn" else 29
        if (kind not in domains[domain] or not index.isascii() or not index.isdecimal() or
                int(index) > limit or str(int(index)) != index):
            raise ValueError(f"invalid {domain} entry: {identity}")
        nodes = {node["id"]: node for node in flow["nodes"]}
        visited, active = set(), set()

        def visit(key):
            if key in active:
                raise ValueError(f"cycle in immediate FDPS flow: {identity}/{key}")
            if key in visited:
                return
            node = nodes[key]
            op, args = node["op"], node["args"]
            if op not in domains[domain][kind] or "logic" not in node.get("views", ["logic"]):
                raise ValueError(f"unsupported {kind} operation: {op}")
            if op == "release" and args[0] >= args[1]:
                raise ValueError("empty or reversed release range")
            if op == "result" and kind == "bad_ending" and args[0] not in (0, 1):
                raise ValueError("ending predicate requires a boolean result")
            if op in ("spawn_by_turn", "focus"):
                successor = nodes[node["on"]["next"]]["op"]
                if successor != "end" and (op == "focus" or successor != "focus"):
                    raise ValueError(f"{op} must finish the turn action")
            active.add(key)
            for child in node["on"].values():
                visit(child)
            active.remove(key)
            visited.add(key)

        visit(flow["entry"])
        if flow.get("entries") or len(visited) != len(nodes):
            raise ValueError(f"unexpected alternate entry in {identity}")


def plain(t, names):
    t.plain(**{key: key for key in names.split()})


def bounds(values, low, high, label):
    if any(type(v) is not int or not low <= v <= high for v in values):
        raise ValueError(f"{label}: expected integers in [{low}, {high}]")


def directions(t, key, prefix):
    t.column(prefix + "_dx", key, "x")
    t.column(prefix + "_dy", key, "y")
    if set(zip(t.values[prefix + "_dx"], t.values[prefix + "_dy"])) != {(0, 1), (0, -1), (1, 0), (-1, 0)}:
        raise ValueError(f"{key}: four cardinal directions required")


def attack_terrain(t):
    t.rows("k_fdps_terrain_modifiers", "terrain", "attack_percent defense_percent")
    for row in t.values["k_fdps_terrain_modifiers"]:
        bounds(row, -100, 100, "terrain")


def fdps_battle(t):
    directions(t, "route_directions", "route")
    plain(t, "terrain_exempt_classes status_immune_classes status_immune_icons map_spells damage_spells")
    for key in ("terrain_exempt_classes", "status_immune_classes", "map_spells", "damage_spells"):
        bounds(t.values[key], 0, 39, key)
    if set(t.values["map_spells"]) & set(t.values["damage_spells"]):
        raise ValueError("conflicting spell presentation")


def fdps_motion(t):
    directions(t, "walk_directions", "walk")


def fdps_opening(t):
    t.record("scene_scripts", "scenes", "new_game epilogue")
    t.rows("victory_scripts", "victory_scripts", "stage script")
    t.record("stage26_scripts", "stage26_scripts", "bad good")
    t.rows("opening_conditions", "opening_conditions", "stage actor poison_turns hp")
    t.record("stage26_bonus", "stage26_bonus", "actor repetitions experience")
    stages = [stage for stage, _ in t.values["victory_scripts"]]
    bounds(stages, 0, 29, "victory script stage")
    if len(set(stages)) != len(stages):
        raise ValueError("duplicate victory script stage")
    for stage, actor, _, _ in t.values["opening_conditions"]:
        bounds([stage], 0, 29, "opening stage")
        bounds([actor], 0, 95, "opening actor")
    actor, repetitions, experience = t.values["stage26_bonus"]
    bounds([actor], 0, 95, "bonus actor")
    bounds([repetitions, experience], 1, 99, "bonus experience")


def fdps_growth(t):
    t.record("level_limits", "level_limits", "normal exception_icon exception")
    plain(t, "promotion_items")
    normal, _, exception = t.values["level_limits"]
    bounds((normal, exception), 1, 255, "level limit")
    bounds(t.values["promotion_items"], 0, 250, "promotion item")


def fdps_cel(t):
    for mode in ("plain", "mix", "tint", "recolor"):
        for unit in ("run", "pixel"):
            field = f"{mode}_{unit}"
            t.column(field, "raster_costs", field)


def fdps_scene(t):
    t.record("opening_images", "opening_images", "icon face shadow cursor status message command hud number")
    t.record("village_images", "village_images", "map sign item_shop weapon_shop hidden_shop church window selection")
    t.record("revival_images", "revival_images", "revival")
    t.record("save_images", "save_images", "slots selection")
    plain(t, "range_strength unit_menu_frames system_menu_frames item_menu_frames message_slide_top "
             "field_number_height status_label_x cure_glyphs miss_glyphs turn_number_x level_number_offsets translucent_icons")
    t.rows("cursor_axis", "spell_cursor", "axis_x axis_y")
    t.rows("cursor_corner", "spell_cursor", "corner_x corner_y")
    t.column("cursor_inner", "spell_cursor", "inner_frame")
    t.rows("menu_palette", "menu_palette", "red green blue")
    for row in t.values["menu_palette"]:
        bounds(row, 0, 63, "VGA palette")
    bounds(t.values["range_strength"], 0, 16, "blend weight")
    bounds(t.values["message_slide_top"], 0, 199, "message slide")
    # 四块面板都直接从 320×200 的背景复制；下方的源图从第 108 行起。
    for field, low, high in (("left", -133, 187), ("bottom", 108, 199),
                             ("right", 0, 319), ("top", 0, 44)):
        symbol = "inventory_" + field
        t.column(symbol, "inventory_slide", field)
        bounds(t.values[symbol], low, high, symbol)
    bounds(t.values["status_label_x"], -320, 320, "status glyph position")
    bounds(t.values["turn_number_x"], -320, 320, "turn number position")
    bounds(t.values["level_number_offsets"], 0, 164 * 66 - 1, "level panel offset")


def fdps_village_scene(t):
    t.column("village_x", "destinations", "x")
    t.column("village_y", "destinations", "y")
    bounds(t.values["village_x"], 0, 296, "village x")
    bounds(t.values["village_y"], 0, 176, "village y")
    plain(t, "zoom_depth growth_fragments")
    bounds(t.values["zoom_depth"], 0, 1999, "village zoom")
    t.rows("water_palette", "water_palette", "red green blue")
    for row in t.values["water_palette"]:
        bounds(row, 0, 63, "VGA palette")
    t.rows("shop_greetings", "shops", "greeting returning")
    frames, counts = "shop_frames", "shop_command_count"
    t.bound.update((frames, counts))
    if t.reading:
        t.values[frames], t.values[counts] = [], []
    for i in range(t.extent(frames)):
        path = ("shops", i, "command_frames")
        if t.reading:
            row = t.field(path)
            if not isinstance(row, list) or not 1 <= len(row) <= 6:
                raise ValueError("shop requires 1 to 6 commands")
            t.values[counts].append(len(row))
            t.values[frames].append(row + [0] * (6 - len(row)))
        else:
            t.field(path, t.values[frames][i][:t.values[counts][i]])


def fdps_interface(t):
    t.record("round_clips", "round_clips", "poison enemy player")
    plain(t, "glyph_delay_us menu_open_radii secret_keys")
    t.column("duel_recoil_x", "duel_recoil", "x")
    t.column("duel_recoil_y", "duel_recoil", "y")
    t.bind("direct_stages", ("field_stages", "direct"))
    t.bind("program_stages", ("field_stages", "verified_program"))
    stages = t.values["direct_stages"] + t.values["program_stages"]
    bounds(stages, 0, 29, "field stage")
    if len(stages) != len(set(stages)):
        raise ValueError("duplicate field stage")
    for axis in ("duel_recoil_x", "duel_recoil_y"):
        bounds(t.values[axis], -320, 320, axis)


def fdps_numbers(t):
    plain(t, "decimal_glyphs")


def fdps_media(t):
    t.rows("terrain_tables", "terrain_palettes", "stage first count red_offset green_offset blue_offset")
    t.rows("terrain_aliases", "terrain_aliases", "stage source")
    t.rows("cutscenes", "cutscenes", "name video wave")
    stages = set()
    for stage, first, count, *offsets in t.values["terrain_tables"]:
        if stage in stages or not 0 <= stage < 30 or not 1 <= count <= 15 or not 0 <= first <= 256 - count:
            raise ValueError("invalid terrain palette")
        bounds(offsets, 0, 373301 - count, "FDPS.EXE palette source")
        stages.add(stage)
    sources = stages.copy()
    for stage, source in t.values["terrain_aliases"]:
        if stage in stages or not 0 <= stage < 30 or source not in sources:
            raise ValueError("invalid terrain palette alias")
        stages.add(stage)
    if [name for name, _, _ in t.values["cutscenes"]] != ["FD1", "FD2", "END"]:
        raise ValueError("cutscenes must define FD1, FD2, END in order")


def fdps_turn_events(t):
    symbol = "k_fdps_field_turn_sequences"
    t.rows(symbol, "sequences", "stage turn side event dialogue_before group dialogue_after result")
    rows = t.values[symbol]
    if len({tuple(row[:4]) for row in rows}) != len(rows) or any(
            stage >= 30 or turn in (0, 255) or side not in (0, 1, 2) or event == 255 or
            result not in (0, 1) or not (before or group or after or result)
            for stage, turn, side, event, before, group, after, result in rows):
        raise ValueError("invalid FDPS turn event sequence")
    with_dialogue = {tuple(row[:4]) for row in rows if row[4] or row[6]}
    with_focus = {tuple(row[:4]) for row in rows if not row[4] and row[5] and row[6]}
    sequence_keys = {tuple(row[:4]) for row in rows}
    symbol = "k_fdps_field_turn_scripts"
    t.rows(symbol, "scripts", "stage turn side event script strategy_actor strategy_mode")
    rows = t.values[symbol]
    keys = {tuple(row[:4]) for row in rows}
    if len(keys) != len(rows) or keys & sequence_keys or any(
            stage >= 30 or turn in (0, 255) or side not in (0, 1, 2) or event == 255 or
            not 1 <= script <= 99 or mode >= 16 or (actor >= 96 and (actor != 255 or mode))
            for stage, turn, side, event, script, actor, mode in rows):
        raise ValueError("invalid FDPS turn event script")
    symbol = "k_fdps_field_turn_followups"
    t.rows(symbol, "followups", "stage turn side event focus_slot focus_frames next_focus_slot next_focus_frames "
           "release_first release_end "
           "release_second_first release_second_end")
    rows = t.values[symbol]
    keys = {tuple(row[:4]) for row in rows}
    if len(keys) != len(rows) or not keys <= with_dialogue or any(
            (row[5] and (tuple(row[:4]) not in with_focus or row[4] >= 96)) or (not row[5] and row[4]) or
            (row[7] and (not row[5] or row[6] >= 96)) or (not row[7] and row[6])
            for row in rows):
        raise ValueError("invalid FDPS turn event follow-up")
    for _, _, _, _, _, focus_frames, _, _, first, end, second, second_end in rows:
        second_valid = (second, second_end) == (0, 0) or (
            0 <= second < second_end <= 96 and (end <= second or second_end <= first))
        focus_only = focus_frames and (first, end, second, second_end) == (0, 0, 0, 0)
        if not focus_only and (not 0 <= first < end <= 96 or not second_valid):
            raise ValueError("invalid FDPS turn event AI slots")
    symbol = "k_fdps_field_turn_steps"
    t.rows(symbol, "steps", "stage turn side event group dialogue focus_x focus_y focus_frames "
           "strategy_first strategy_end strategy_mode")
    rows = t.values[symbol]
    order = [tuple(row[:4]) for row in rows]
    if order != sorted(order) or set(order) & (sequence_keys | {
            tuple(row[:4]) for row in t.values["k_fdps_field_turn_scripts"]}):
        raise ValueError("FDPS turn event steps must be contiguous with no other definition")
    for stage, turn, side, event, group, dialogue, x, y, frames, first, end, mode in rows:
        if (stage >= 30 or turn in (0, 255) or side not in (0, 1, 2) or event == 255 or
                not (group or dialogue or frames or end) or (dialogue and frames) or
                (not frames and (x or y)) or
                (end and (not 0 <= first < end <= 96 or mode >= 16)) or
                (not end and (first or mode))):
            raise ValueError("invalid FDPS turn event step")
    symbol = "k_fdps_field_arrival_sequences"
    t.rows(symbol, "arrivals", "stage event state_byte dialogue group_before group_after "
           "focus_x focus_y next_focus_x next_focus_y focus_frames latch_after_dialogue mover_sides "
           "release_first release_end spawn_us")
    rows = t.values[symbol]
    if len({tuple(row[:2]) for row in rows}) != len(rows) or any(
            stage >= 30 or event == 255 or state_byte >= 32 or not (before or after) or
            (not dialogue and (after or frames or latch or end or spawn_us)) or
            (not frames and (x or y or next_x or next_y)) or latch > 1 or not 1 <= sides <= 7 or
            ((first, end) != (0, 0) and not 0 <= first < end <= 96) or (spawn_us and not before)
            for stage, event, state_byte, dialogue, before, after, x, y, next_x, next_y, frames, latch, sides,
            first, end, spawn_us in rows):
        raise ValueError("invalid FDPS arrival event sequence")
    sequence_keys = {tuple(row[:2]) for row in rows}
    symbol = "k_fdps_field_arrival_strategies"
    t.rows(symbol, "arrival_strategies", "stage event mover_side state_byte first end mode second_first second_end second_mode")
    rows = t.values[symbol]
    keys = {tuple(row[:2]) for row in rows}
    if len(keys) != len(rows) or keys & sequence_keys or any(
            stage >= 30 or event == 255 or side not in (0, 1, 2, 255) or
            (state >= 32 and state != 255) or not 0 <= first < end <= 96 or mode >= 16 or
            ((next_first, next_end, next_mode) != (0, 0, 0) and
             (not end <= next_first < next_end <= 96 or next_mode >= 16))
            for stage, event, side, state, first, end, mode, next_first, next_end, next_mode in rows):
        raise ValueError("invalid FDPS arrival event strategy")
    sequence_keys |= keys
    symbol = "k_fdps_field_arrival_scripts"
    t.rows(symbol, "arrival_scripts", "stage event state_byte script strategy_first strategy_end strategy_mode "
           "goal_actor goal_x goal_y")
    rows = t.values[symbol]
    keys = {tuple(row[:2]) for row in rows}
    if len(keys) != len(rows) or keys & sequence_keys or any(
            stage >= 30 or event == 255 or state >= 32 or not 1 <= script <= 99 or
            not 0 <= first < end <= 96 or mode >= 16 or goal >= 96 or first <= goal < end
            for stage, event, state, script, first, end, mode, goal, _, _ in rows):
        raise ValueError("invalid FDPS arrival event script")
    sequence_keys |= keys
    symbol = "k_fdps_field_arrival_departures"
    t.rows(symbol, "arrival_departures", "stage event state_byte first end dialogue_first dialogue_split "
           "dialogue_low dialogue_high reward_actor reward_two reward_three reward_four")
    rows = t.values[symbol]
    keys = {tuple(row[:2]) for row in rows}
    if len(keys) != len(rows) or keys & sequence_keys or any(
            stage >= 30 or event == 255 or state >= 32 or not 0 <= first < split < end <= 96 or
            not 0 < dialogue <= dialogue + end - first <= min(low, high) or low == high or
            reward >= 96 or first <= reward < end or 255 in (two, three, four)
            for stage, event, state, first, end, dialogue, split, low, high, reward, two, three, four in rows):
        raise ValueError("invalid FDPS arrival event departure")
    fdps_landing_events(t, sequence_keys | keys)


def fdps_landing_events(t, reserved):
    rules = "k_fdps_field_landings"
    steps = "k_fdps_field_landing_steps"
    t.rows(rules, "landing_events", "stage event mode actor character sides turn_limit state_byte required_item "
           "needs_space first end minimum_funds")
    # 与 session.c 中的落点原语编号一致。JSON 保留操作名。
    fields = {
        "spawn": ("group",),
        "focus": ("x", "y", "frames"),
        "dialogue": ("fragment", "portrait", "cursor"),
        "latch": ("state_byte",),
        "exchange": ("remove_item", "grant_item"),
        "strategy": ("first", "end", "mode"),
        "show_last_actor": ("flags", "frames"),
        "grant": ("item",),
        "check_item": ("item", "missing_step"),
        "jump": ("step",),
        "choice": ("fragment", "portrait", "refused_step"),
        "remove": ("item",),
        "funds": ("amount", "debit"),
        "refresh_stats": (),
    }
    names = tuple(fields)
    t.bound.add(steps)
    if t.reading:
        rows = []
        for i in range(t.extent(steps)):
            op = t.field(("landing_steps", i, "op"))
            opcode = names.index(op)
            args = [t.field(("landing_steps", i, field)) for field in fields[op]]
            rows.append([opcode, *args, *([0] * (3 - len(args)))])
        t.values[steps] = rows
    else:
        for i, (op, a, b, c) in enumerate(t.values[steps]):
            name = t.field(("landing_steps", i, "op"), names[op])
            for field, value in zip(fields[name], (a, b, c)):
                t.field(("landing_steps", i, field), value)
    keys = set(reserved)
    offset = 0
    for stage, event, mode, actor, character, sides, last_turn, state, item, space, first, end, funds in t.values[rules]:
        if (stage >= 30 or event == 255 or (stage, event) in keys or mode not in (0, 1) or
                (actor != 255 and actor >= 96) or (character != 255 and character >= 96) or
                not 1 <= sides <= 7 or last_turn == 255 or (state != 255 and state >= 32) or
                space not in (0, 1) or not offset == first < end <= t.extent(steps)):
            raise ValueError("invalid FDPS landing event")
        keys.add((stage, event))
        offset = end
        for i, (op, a, b, c) in enumerate(t.values[steps][first:end], first):
            valid = {
                "spawn": 0 < a < 255 and b == c == 0,
                "focus": a < 256 and c > 0,
                "dialogue": 0 < a < 255 and b != 255 and c in (0, 1),
                "latch": a == state < 32 and b == c == 0,
                "exchange": a == item != 255 and b != 255 and a != b and c == 0,
                "strategy": a < 96 and (b == 0 or a < b <= 96) and c < 16,
                "show_last_actor": a == 1 and b > 0 and c == 0,
                "grant": a < 255 and b == c == 0,
                "check_item": a < 255 and i < b <= end and c == 0,
                "jump": i < a <= end and b == c == 0,
                "choice": mode == 1 and 0 < a < 255 and 0 < b < 255 and i < c <= end,
                "remove": a < 255 and b == c == 0,
                "funds": a > 0 and (b == 0 or (b == 1 and funds >= a)) and c == 0,
                "refresh_stats": a == b == c == 0,
            }[names[op]]
            if not valid:
                raise ValueError(f"invalid FDPS landing event {event} step {names[op]}")
    if offset != t.extent(steps):
        raise ValueError("unused FDPS landing steps")


def fdps_village(t):
    t.plain(revival_prices="k_fdps_revival_prices", church_glow_by_class="k_fdps_church_glow_by_class")


LAYOUTS = {f.__name__: f for f in (attack_terrain, fdps_turn_events, fdps_village, fdps_battle, fdps_motion, fdps_growth, fdps_cel,
                                   fdps_scene, fdps_village_scene, fdps_interface, fdps_numbers, fdps_media, fdps_opening)}
