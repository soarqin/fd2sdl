"""FDPSSDL 具名冷表。光盘、安装归档和活动快照仍由游戏读取。"""

STRUCT_TYPES = {
    "fdps_terrain_modifier": ("int32_t", "int32_t"),
    "fdps_cursor_offset": ("int8_t", "int8_t"),
    "fdps_inspect_motion": ("uint8_t", "uint8_t", "int8_t", "uint8_t", "uint8_t"),
    "fdps_terrain_source": ("uint8_t",) * 3 + ("uint32_t",) * 3,
    "fdps_cutscene": ("resource_name",) * 3,
    "fdps_victory_script": ("uint8_t", "uint8_t", "int8_t", "resource_name"),
    "fdps_opening_condition": ("uint8_t", "uint8_t", "uint8_t", "uint16_t"),
    "fdps_scene_actor_stats": ("uint8_t",) * 7 + ("int16_t",) * 3 + ("uint16_t",) * 2,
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
    outcome_query = query | {"victory_dialogue", "victory_story", "ally_fallen", "on_row_or_absent", "all_absent",
                             "latch_defeat", "previous_result", "has_result", "map_flag", "map_byte_equals",
                             "item_space", "turn_at_most"}
    reward = {"victory_dialogue", "has_item", "remove_item", "item_space", "give_item", "result"}
    story = {"spawn_group", "dialogue", "victory_dialogue", "question", "unit_flags", "isolate_duel", "set_flag", "result"}
    outcome = outcome_query | reward | story
    domains = {
        "village_service": {"shop": {"panel","chapter_talk","commands"},
                            "purchase": {"has_equipment_offer","trade_in_question","quote_item","trade_space",
                                         "trade_funds","trade_refund","trade_notice","trade_question","trade_payment","panel","trade_list"},
                            "sale": {"panel","quote_item","trade_question","trade_payment","trade_list"},
                            "inventory": {"panel","trade_notice","trade_list"},
                            "promotion": {"panel","trade_notice","commands","rank_candidates","choose_rank",
                                          "rank_quote","rank_film","rank_page","rank_movement","rank_finish"},
                            "equip": {"panel","choose_member","has_items","member_message","equip_open",
                                      "choose_equipment","wear_item","status_close","commands"},
                            "inspect": {"panel","choose_member","inspect_items","has_spell_page","inspect_spells",
                                        "status_close","commands"},
                            "transfer": {"panel","member_message","transfer_to"},
                            "bonus": {"bonus_date","panel","bonus_page","wheel_fade","wheel_steps","wheel_wait",
                                      "party_gift","mark_bonus","greeting"},
                            "tavern": {"panel","save_slots","load_slots","question","reply","commands","village","quit"}},
        "deployment": {"stage": {"recruit", "deploy", "script", "clear_actions"},
                       "demo": {"recruit", "deploy", "demo_position", "learn_spell", "demo_start"},
                       "rooms": {"question", "dialogue", "select_group", "script"},
                       "ray": {"choose_item", "focus_unit", "delay", "face_target", "flash_white", "sweep_ray",
                               "world_frames", "item_damage", "show_damage", "fallen", "spin", "remove_target",
                               "explosion", "mark_acted", "script"}},
        "field_command": {"field": {"question", "reply", "march", "end_turn", "field_menu"},
                          "chest": {"question", "message", "chest_hidden", "chest_sound", "chest_event", "chest_funds", "chest_nonzero",
                                    "chest_space", "chest_message", "chest_award", "chest_exchange", "field"},
                          "system": {"question", "reply", "message", "write_active", "read_active", "field", "resume", "quit", "save_menu"}},
        "field_turn": {"turn": {"turn_is", "release", "spawn_by_turn", "focus", "end"},
                       "revival": {"caster_icons", "next_absent", "target_icon", "nearest_free", "focus_target",
                                   "fade_white", "poison_saf", "restore_unit", "end"},
                       "player_mp_recovery": {"recover_mp_equipped", "recover_mp_carried", "end"}},
        "field_item": {"item": {"speaker_is", "has_item", "dialogue", "raise_stats", "learn_spell", "raise_max_hp",
                                "consume", "refresh_equipment", "remove_item", "give_item", "end"},
                       "quake": {"earthquake_sound", "shake_map", "restore_camera", "end"},
                       "spell_effect": {"boost_targets", "teleport_target", "repeat_target_saf", "end"},
                       "spell_intro": {"map_overlay_saf", "quake_film", "fade_in_map", "earthquake_sound", "shake_map", "restore_camera", "end"},
                       "damage": {"attack_saf", "earthquake_sound", "shake_map", "restore_camera", "damage_targets",
                                  "effect_is", "consume", "resolve_fallen", "end"}},
        "campaign": {"outcome": outcome, "after_defeat": outcome,
                     "before_outcome": {"turn_at_most", "release_by_turn", "end"},
                     "fallen": {"clear_enemy_hp", "turn_at_most", "absent", "spawn_group", "dialogue", "question",
                                "unit_flags", "set_flag", "release", "result", "end", "recipient_character",
                                "strategy", "map_flag", "all_absent", "terrain", "spawn_fixed", "focus_actor",
                                "recipient_item_space", "give_recipient_item", "recipient_has_item", "remove_recipient_item"},
                     "retreat": {"map_flag", "restore_members", "clear_enemy_hp", "end"}, "bad_ending": query,
                     "chapter": {"from_manual_slot", "visit_village", "manual_save", "begin_chapter"},
                     "prepare": {"bad_ending", "has_item", "base_icons", "remove_item", "give_item", "alternate_script",
                                 "clear_enemy_hp", "finish_retreat", "learn_spell", "sync_roster", "map_flag", "unit_flags", "side_flags", "clear_strategy", "restore_members", "end"}},
    }
    domain = document["domain"]
    if domain not in domains:
        raise ValueError(f"unknown FDPS flow domain: {domain}")
    if entries is None:
        flows = {flow["id"]: flow for flow in document["flows"]}
        entries = {**flows, **{alias: flows[target] for alias, target in document.get("bindings", {}).items()}}
    for identity, flow in entries.items():
        kind, _, index = identity.partition(".")
        if domain == "campaign" and kind == "fallen":
            index, separator, event = index.partition(".")
            if not separator or not event.isascii() or not event.isdecimal() or str(int(event)) != event or int(event) > 254:
                raise ValueError(f"invalid fallen event: {identity}")
        limit = {"field_turn": 254, "campaign": 29, "deployment": 29, "field_command": 3, "field_item": 35,
                 "village_service": 3}[domain]
        if (kind not in domains[domain] or not index.isascii() or not index.isdecimal() or
                int(index) > limit or str(int(index)) != index):
            raise ValueError(f"invalid {domain} entry: {identity}")
        nodes = {node["id"]: node for node in flow["nodes"]}
        if kind == "revival":
            caster = nodes[flow["entry"]]
            scan = nodes[caster["on"]["yes"]] if caster["op"] == "caster_icons" else None
            if (not scan or scan["op"] != "next_absent" or caster["args"][0] > caster["args"][1] or
                    any(nodes[n["on"]["no"]]["op"] != "end" for n in (caster, scan))):
                raise ValueError(f"invalid revival actor scan: {identity}")
            target = nodes[scan["on"]["yes"]]
            if target["op"] != "target_icon" or target["args"][0] not in scan["args"]:
                raise ValueError(f"invalid revival target selection: {identity}")
            for first in target["on"].values():
                node = nodes[first]
                for op in ("nearest_free", "focus_target", "fade_white", "poison_saf", "restore_unit"):
                    if node["op"] != op:
                        raise ValueError(f"invalid revival presentation or commit order: {identity}")
                    node = nodes[node["on"]["next"]]
                if node is not scan:
                    raise ValueError(f"revival must advance to the next actor: {identity}")
        if kind == "player_mp_recovery":
            node = nodes[flow["entry"]]
            for op in ("recover_mp_equipped", "recover_mp_equipped", "recover_mp_carried", "end"):
                if node["op"] != op:
                    raise ValueError(f"invalid player MP recovery order: {identity}")
                if op != "end":
                    node = nodes[node["on"]["next"]]
        if domain == "field_item" and kind == "damage":
            if index == "4":
                paths = [("next", ("earthquake_sound", "shake_map", "restore_camera", "damage_targets", "consume", "resolve_fallen", "end"))]
            elif index == "30":
                paths = [("next", ("damage_targets", "resolve_fallen", "end"))]
            else:
                start = ("attack_saf", "damage_targets", "effect_is")
                paths = [("yes", (*start, "consume", "resolve_fallen", "end")), ("no", (*start, "resolve_fallen", "end"))]
            for edge, operations in paths:
                node = nodes[flow["entry"]]
                for op in operations:
                    edges = {"yes", "no"} if op == "effect_is" else set() if op == "end" else {"next"}
                    if node["op"] != op or set(node["on"]) != edges:
                        raise ValueError(f"invalid damage item order at {identity}/{node['id']}")
                    if op != "end":
                        node = nodes[node["on"][edge if op == "effect_is" else "next"]]
        if domain == "field_item" and kind in ("quake", "spell_intro", "spell_effect"):
            node = nodes[flow["entry"]]
            intro = ("quake_film", "fade_in_map") if identity == "spell_intro.11" else ()
            steps = ("map_overlay_saf", "end") if identity == "spell_intro.33" else (
                *intro, "earthquake_sound", "shake_map", "restore_camera", "end")
            if identity == "spell_effect.20":
                steps = ("boost_targets",) * 3 + ("end",)
            elif identity == "spell_effect.21":
                steps = ("teleport_target", "repeat_target_saf", "end")
            for op in steps:
                edges = set() if op == "end" else {"next"}
                if node["op"] != op or set(node["on"]) != edges:
                    raise ValueError(f"invalid field presentation at {identity}/{node['id']}, expected {op}")
                if edges:
                    node = nodes[node["on"]["next"]]
        if domain == "field_item" and kind == "item":
            if nodes[flow["entry"]]["op"] != "speaker_is":
                raise ValueError(f"conditional item must select a portrait first: {identity}")
            pending, seen = [(flow["entry"], False)], set()
            while pending:
                key, acknowledged = pending.pop()
                if (key, acknowledged) in seen:
                    continue
                seen.add((key, acknowledged))
                node = nodes[key]
                op = node["op"]
                if op == "dialogue":
                    valid = not acknowledged and set(node["on"]) == {"ack"}
                elif op in ("speaker_is", "has_item"):
                    valid = not acknowledged and set(node["on"]) == {"yes", "no"}
                else:
                    valid = acknowledged and set(node["on"]) == (set() if op == "end" else {"next"})
                if not valid:
                    raise ValueError(f"invalid action or transition at conditional item {identity}/{key}")
                pending.extend((child, acknowledged or op == "dialogue") for child in node["on"].values())
        if kind == "before_outcome":
            guard = nodes[flow["entry"]]
            if (guard["op"] != "turn_at_most" or nodes[guard["on"]["no"]]["op"] != "end" or
                    any(node["args"][0] + guard["args"][0] >= 96 for node in nodes.values() if node["op"] == "release_by_turn")):
                raise ValueError(f"strategy release exceeds the field actor table: {identity}")
        if kind in ("outcome", "after_defeat"):
            # 查询必须纯读。确认对白或实际进入胜利剧情之后，才能提交增援、奖品和答复。
            pending, seen = [(flow["entry"], "query")], set()
            while pending:
                key, phase = pending.pop()
                if (key, phase) in seen:
                    continue
                seen.add((key, phase))
                node = nodes[key]
                op = node["op"]
                if phase == "query" and op not in outcome_query:
                    raise ValueError(f"victory inventory before dialogue or story: {identity}/{key}")
                if phase == "reward" and (op not in reward or (op == "result" and node["args"] != [3])):
                    raise ValueError(f"invalid victory dialogue continuation: {identity}/{key}")
                if phase == "story" and (op not in story or (op == "result" and node["args"] not in ([0], [3]))):
                    raise ValueError(f"invalid victory story continuation: {identity}/{key}")
                if op == "victory_dialogue":
                    phase = "reward"
                elif op == "victory_story":
                    phase = "story"
                pending.extend((child, phase) for child in node["on"].values())
        if kind == "retreat":
            start = nodes[flow["entry"]]
            if start["op"] == "map_flag":
                restore = nodes[start["on"]["yes"]]
                if restore["op"] != "restore_members" or restore["on"]["next"] != start["on"]["no"]:
                    raise ValueError(f"duel recovery must rejoin the enemy retreat: {identity}")
                start = nodes[start["on"]["no"]]
            if start["op"] != "clear_enemy_hp" or nodes[start["on"]["next"]]["op"] != "end":
                raise ValueError(f"victory retreat must clear enemy HP before finishing: {identity}")
        if kind == "stage" and sum(node["op"] == "deploy" for node in nodes.values()) != 1:
            raise ValueError(f"chapter must deploy its map once: {identity}")
        if domain == "field_command" and kind != "chest":
            question = nodes[flow["entry"]]
            if question["op"] != "question":
                raise ValueError("field command must start with a question")
            for answer, successor in question["on"].items():
                target = nodes[successor]
                replies = [target]
                if answer == "yes" and target["op"] == "write_active":
                    replies = [nodes[key] for key in target["on"].values()]
                for reply in replies:
                    if reply["op"] != "reply":
                        raise ValueError("field command requires a reply before closing")
                    result = nodes[reply["on"]["next"]]
                    if answer == "yes" and target is reply and result["op"] == "read_active":
                        failure = nodes[result["on"]["error"]]
                        if (nodes[result["on"]["next"]]["op"] != "resume" or failure["op"] != "message" or
                                nodes[failure["on"]["next"]]["op"] != "field"):
                            raise ValueError("invalid field load handoff")
                    elif result["on"] or result["op"] == "resume":
                        raise ValueError("invalid field command handoff")
        visited, active = set(), set()

        def visit(key):
            if key in active:
                # 复活后继续扫描下一槽，运行时游标最多前进到 actor_count。
                if kind == "revival" and nodes[key]["op"] == "next_absent":
                    return
                # 名单每次回到同一入口，都必须等新的一次玩家选择。
                if (kind in ("inspect", "equip") and nodes[key]["op"] == "panel" and
                        nodes[nodes[key]["on"]["next"]]["op"] == "choose_member"):
                    return
                if kind == "equip" and nodes[key]["op"] == "choose_equipment":
                    return
                if kind == "promotion" and key == flow["entry"] and nodes[key]["op"] == "panel":
                    # 收起再打开教堂面板后，候选名单等新按键，空名单等提示超时或按键。
                    opened = nodes[nodes[key]["on"]["next"]]
                    if opened["op"] == "panel":
                        scan = nodes[opened["on"]["next"]]
                        if (scan["op"] == "rank_candidates" and nodes[scan["on"]["yes"]]["op"] == "choose_rank"
                                and nodes[scan["on"]["no"]]["op"] == "trade_notice"):
                            return
                raise ValueError(f"cycle in immediate FDPS flow: {identity}/{key}")
            if key in visited:
                return
            node = nodes[key]
            op, args = node["op"], node["args"]
            if op not in domains[domain][kind] or "logic" not in node.get("views", ["logic"]):
                raise ValueError(f"unsupported {kind} operation: {op}")
            if op == "script" and node["on"] and (kind != "stage" or nodes[node["on"]["next"]]["op"] != "clear_actions"):
                raise ValueError("unsupported chapter return after script")
            if kind == "stage" and op in ("recruit", "deploy") and nodes[node["on"]["next"]]["op"] == "clear_actions":
                raise ValueError("chapter actions must be cleared after the script")
            if op in ("release", "unit_flags", "all_absent") and args[0] >= args[1]:
                raise ValueError("empty or reversed release range")
            if op == "focus_actor" and nodes[node["on"]["next"]]["op"] != "dialogue":
                raise ValueError("fallen event focus must lead to dialogue")
            if op == "finish_retreat" and f"retreat.{index}" not in entries:
                raise ValueError(f"missing victory retreat for {identity}")
            if op == "result" and kind == "bad_ending" and args[0] not in (0, 1):
                raise ValueError("ending predicate requires a boolean result")
            if op == "result" and kind == "fallen" and args != [3]:
                raise ValueError("unsupported fallen event result")
            if op == "from_manual_slot" and any(nodes[target]["op"] == op for target in node["on"].values()):
                raise ValueError("chapter entry must reach a destination after checking the load source")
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
    plain(t, "terrain_exempt_classes status_immune_classes status_immune_icons map_spells damage_spells backdrop_spells")
    for key in ("terrain_exempt_classes", "status_immune_classes", "map_spells", "damage_spells", "backdrop_spells"):
        bounds(t.values[key], 0, 39, key)
    spells = t.values["map_spells"] + t.values["damage_spells"] + t.values["backdrop_spells"]
    if len(set(spells)) != len(spells):
        raise ValueError("conflicting spell presentation")


def fdps_motion(t):
    directions(t, "walk_directions", "walk")


def fdps_opening(t):
    t.record("scene_scripts", "scenes", "new_game epilogue")
    plain(t, "chapter_focus_slots")
    bounds(t.values["chapter_focus_slots"], 0, 95, "chapter focus slot")
    t.rows("victory_scripts", "victory_scripts", "stage alternate next_stage script")
    t.rows("opening_conditions", "opening_conditions", "stage actor poison_turns hp")
    t.rows("scene_actor_stats", "scene_actor_stats", "map template character level byte_1f class_id movement attack defense accuracy hp mp")
    t.record("stage26_bonus", "stage26_bonus", "actor repetitions experience")
    routes = set()
    for stage, alternate, next_stage, _ in t.values["victory_scripts"]:
        bounds([stage], 0, 29, "victory script stage")
        bounds([alternate], 0, 1, "victory script branch")
        bounds([next_stage], -1, 29, "victory destination")
        if (stage, alternate) in routes:
            raise ValueError("duplicate victory script branch")
        routes.add((stage, alternate))
    if any((stage, 0) not in routes for stage, _ in routes):
        raise ValueError("missing ordinary victory script")
    for stage, actor, _, _ in t.values["opening_conditions"]:
        bounds([stage], 0, 29, "opening stage")
        bounds([actor], 0, 95, "opening actor")
    templates = set()
    for map_id, index, character, level, *_ in t.values["scene_actor_stats"]:
        bounds([map_id], 30, 99, "story map")
        bounds([character], 151, 255, "story character")
        bounds([level], 1, 255, "story character level")
        if (map_id, index) in templates:
            raise ValueError("duplicate story map template")
        templates.add((map_id, index))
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
    t.record("village_images", "village_images", "map sign item_shop weapon_shop hidden_shop church tavern window selection")
    t.record("revival_images", "revival_images", "revival")
    t.record("information_images", "information_images", "panel")
    t.rows("information_pieces", "information_pieces", "left top width height")
    plain(t, "information_open_y information_close_y inspect_drop_y overview_side_colors")
    bounds(t.values["overview_side_colors"], 0, 248, "field overview marker color")
    bounds(t.values["inspect_drop_y"], 0, 176, "inspection portrait y")
    t.rows("inspect_motion", "inspect_motion", "ticks y dy pose inverted")
    for ticks, y, dy, pose, inverted in t.values["inspect_motion"]:
        if ticks < 1 or pose not in (0, 3, 6, 9) or inverted not in (0, 1):
            raise ValueError("invalid inspection portrait motion")
        bounds([y, y + (ticks - 1) * dy], 0, 176, "inspection portrait path")
    if sum(row[0] for row in t.values["inspect_motion"]) != 85:
        raise ValueError("inspection portrait must return to its shadow after 85 draws")
    for x, y, w, h in t.values["information_pieces"]:
        if min(x, y) < 0 or min(w, h) <= 0 or x + w > 209 or y + h > 133:
            raise ValueError("information rectangle outside WINFAIL.CEL")
    t.record("save_images", "save_images", "save load selection")
    plain(t, "range_strength unit_menu_frames system_menu_frames settings_menu_frames save_menu_frames item_menu_frames message_slide_top "
             "field_number_height status_label_x cure_glyphs boost_glyphs miss_glyphs turn_number_x level_number_offsets translucent_icons")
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
    t.column("shop_talk", "shops", "talk")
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
    plain(t, "bonus_message_offsets")
    bounds(t.values["bonus_message_offsets"], 0, 3, "bonus message offset")
    plain(t, "spell_flash_dac spell_hit_saf_alias")
    bounds(t.values["spell_hit_saf_alias"], 0, 39, "map spell hit SAF alias")
    for channel in t.values["spell_flash_dac"]:
        bounds(channel, 0, 63, "spell flash DAC")
    t.record("round_clips", "round_clips", "poison enemy player recovery")
    plain(t, "glyph_delay_us menu_open_radii")
    symbol = "secret_keys"
    t.bound.add(symbol)
    if t.reading:
        t.values[symbol] = []
    for i in range(t.extent(symbol)):
        path = (symbol, str(i+1))
        if t.reading:
            row = t.field(path)
            if not isinstance(row, list) or len(row) > 8 or "UNKNOWN" in row:
                raise ValueError("a village key sequence holds up to 8 keys")
            t.values[symbol].append(row + ["UNKNOWN"] * (8-len(row)))
        else:
            row = t.values[symbol][i]
            t.field(path, row[:row.index("UNKNOWN")] if "UNKNOWN" in row else row)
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
