"""同一份原版手工槽依次在武器店、隐藏商店换装，再到酒馆写盘。"""
from pathlib import Path
from struct import pack_into, unpack_from

from fd2_save_checks import decode_save
from fd2_g2_battle_oracle import crypt
from fdps.index_inputs import archived_entries
from fdps_reference_cel import cel_frame
from fdps_reference_church_services import grid, shop_art, SLOT, STRIDE, META


def check_equipment(fixture, written, install):
    old, new = decode_save(fixture), decode_save(written)
    third = SLOT + 2 * STRIDE
    expected = bytearray(old[:-4])
    expected[SLOT:SLOT+META+10] = old[third:third+META+10]
    for slot, item, equipped in ((0,2,False), (1,115,False), (2,3,True), (4,116,True)):
        at = SLOT + 10 + 2 * slot
        assert expected[at:at+2] == bytes((0 if equipped else 64, item))
        expected[at] = 64 if equipped else 0
    tables = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC", ".DAT"))
    table, classes = tables["MISC/ITEM.DAT"], tables["MISC/PROEQU.DAT"]
    assert expected[SLOT+32] == 0
    assert all(table[23*i] in classes[:6] for i in (2,3,115,116))
    assert all(table[23*i] not in classes[:6] for i in (26,180))
    stats = list(unpack_from("<4h", old, third+72))
    for previous, current in ((2,3), (115,116)):
        for i, offset in enumerate((1,5,3,7)):
            stats[i] += unpack_from("<h", table, 23*current+offset)[0] - unpack_from("<h", table, 23*previous+offset)[0]
    pack_into("<4h", expected, SLOT+72, *stats)
    stamp = SLOT + META - 16
    expected[stamp:stamp+16] = new[stamp:stamp+16]
    assert new[:-4] == expected, [(i,x,y) for i,(x,y) in enumerate(zip(new,expected)) if x != y][:32]
    return {"weapon": 3, "armor": 116, "stats": stats, "funds": unpack_from("<I", new, SLOT+META+2)[0]}


def inventory(slot):
    return f"FDPS shop equip inventory member=0 slot={slot}"


def result(slot, item, applied):
    return f"FDPS shop equipment member=0 slot={slot} id={item} equipped={applied}"


def secret_fixture(source):
    raw = bytearray(decode_save(source))
    stage = SLOT + 2*STRIDE + META
    assert raw[stage] == 1
    raw[stage] = 4
    pack_into("<I", raw, len(raw)-4, sum(raw[:-4]))
    return crypt(raw)


HIDDEN_KEYS = [
    ("wrong-first", "RIGHT", "FDPS village selection=2", 2, "BEEP"),
    ("wrong-second", "DOWN", "FDPS village selection=3", 3, "BEEP"),
    ("wrong-third", "RIGHT", "FDPS village selection=4", 4, "BEEP"),
    ("other-chapter-code", "A", None, 4, None),
    ("prefix-s", "S", None, 4, None),
    ("prefix-o", "O", None, 4, None),
    ("restart-s", "S", None, 4, None),
    ("second-o", "O", None, 4, None),
    ("third-a", "A", None, 4, None),
    ("hidden-sign", "R", "FDPS village selection=5", 5, None),
    ("hidden-shop", "ENTER", "FDPS hidden shop SECRET.CEL selection=0", "commands", None),
    ("hidden-exit", "ESC", "FDPS village VILLAGE.CEL selection=5", 5, None),
]


# 物品页的三元组是光标、已装备武器槽和已装备防具槽。每行音效按原版的调用点核对。
ROUTE = [
    ("gate", "LEFT", "FDPS village selection=0", 0, "BEEP"),
    ("weapon-sign", "LEFT", "FDPS village selection=4", 4, "BEEP"),
    ("weapon-shop", "ENTER", "FDPS weapon shop WEAPON.CEL selection=0", "commands", None),
    ("weapon-command", "LEFT", "FDPS shop command selection=4", "commands", "BEEP"),
    ("weapon-roster", "ENTER", "FDPS shop equip roster", "roster", None),
    ("weapon-items", "ENTER", inventory(0), (0,0,1), "OPWIN1"),
    ("first-armor", "DOWN", inventory(1), (1,0,1), "BEEP"),
    ("new-weapon", "DOWN", inventory(2), (2,0,1), "BEEP"),
    ("weapon-equipped", "ENTER", result(2,3,1), (2,2,1), "EQUIP"),
    ("other-class", "DOWN", inventory(3), (3,2,1), "BEEP"),
    ("class-refused", "ENTER", result(3,26,0), (3,2,1), None),
    ("new-armor", "DOWN", inventory(4), (4,2,1), "BEEP"),
    ("potion", "DOWN", inventory(5), (5,2,1), "BEEP"),
    ("potion-refused", "SPACE", result(5,180,0), (5,2,1), None),
    ("close-items", "ESC", "FDPS shop equip roster", "roster", "OPWIN1"),
    ("empty-member", "RIGHT", "FDPS shop member selection=1", "roster", "BEEP"),
    ("empty-message", "ENTER", "FDPS shop empty inventory member=1", "empty", None),
    ("auto-return", None, "FDPS shop equip roster", "roster", None),
    ("first-member", "LEFT", "FDPS shop member selection=0", "roster", "BEEP"),
    ("weapon-done", "ESC", "FDPS shop commands restored selection=4", "commands", None),
    ("weapon-exit", "ESC", "FDPS village VILLAGE.CEL selection=4", 4, None),
    ("secret-first", "RIGHT", "FDPS village selection=0", 0, "BEEP"),
    ("secret-second", "DOWN", "FDPS village selection=1", 1, "BEEP"),
    ("secret-third", "RIGHT", "FDPS village selection=2", 2, "BEEP"),
    ("hidden-sign", "A", "FDPS village selection=5", 5, None),
    ("hidden-shop", "ENTER", "FDPS hidden shop SECRET.CEL selection=0", "commands", None),
    ("hidden-status-command", "LEFT", "FDPS shop command selection=5", "commands", "BEEP"),
    ("hidden-equip-command", "LEFT", "FDPS shop command selection=4", "commands", "BEEP"),
    ("hidden-roster", "ENTER", "FDPS shop equip roster", "roster", None),
    ("hidden-items", "ENTER", inventory(0), (0,2,1), "OPWIN1"),
    ("wrap-last", "UP", inventory(5), (5,2,1), "BEEP"),
    ("choose-armor", "UP", inventory(4), (4,2,1), "BEEP"),
    ("armor-equipped", "ENTER", result(4,116,1), (4,2,4), "EQUIP"),
    ("armor-again", "SPACE", result(4,116,1), (4,2,4), "EQUIP"),
    ("hidden-close-items", "ESC", "FDPS shop equip roster", "roster", "OPWIN1"),
    ("hidden-done", "ESC", "FDPS shop commands restored selection=4", "commands", None),
    ("hidden-exit", "ESC", "FDPS village VILLAGE.CEL selection=5", 5, None),
    ("tavern-return", "RIGHT", "FDPS village selection=1", 1, "BEEP"),
    ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0", "greeting", None),
    ("save-command", "RIGHT", "FDPS shop command selection=1", "greeting", "BEEP"),
    ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0", "save", None),
    ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1", "save", "SURE"),
    ("return-from-save", "ESC", "FDPS shop commands restored selection=1", "returning", None),
]


def record_shop_route(collect, images, rgb, landscape, matches, greeting, returning, picker, route, empty=None):
    art = shop_art(images, rgb, matches)
    status = cel_frame(images["MISC/STATUS.CEL"], 0)
    panes = art("STATUS", 0, (0,0), [(x,y) for x in (16,17,146,149,150,303,304) for y in range(46,194,3)])
    roster = art("COMMAND", 42, (12,147), [(x,y) for x in range(0,25,2) for y in (9,10,11,12)])
    icons = {(slot, icon): art("COMMAND", icon, (155,56+17*slot), grid(24,24,3,3))
             for slot, kind in enumerate((29,30,29,29,30,31)) for icon in (kind, kind+4)}
    def items(screen, selected, weapon, armor):
        if not panes(screen):
            return False
        for slot, kind in enumerate((29,30,29,29,30,31)):
            y = 55 + 17 * slot
            icon = kind + (4 if slot in (weapon, armor) else 0)
            if not icons[slot, icon](screen):
                return False
            if (screen.getpixel((153,y)) != rgb(status.getpixel((153,y)))) != (slot == selected):
                return False
        return True

    shop, count = "WEAPON", 5
    for name, key, _, expect, _ in route:
        if name == "hidden-shop":
            shop, count = "SECRET", 6
        wall = art(shop, 0, (0,0), grid(320,96,13,11))
        if isinstance(expect, int):
            sign = art("CANBAN", expect, (3,174), grid(72,24,3,3))
            check = lambda s: matches(s, landscape) and sign(s)
        elif isinstance(expect, tuple):
            check = lambda s: items(s, *expect)
        elif expect == "commands":
            command = art("COMMAND", 36, (299-26*count,106), grid(24,24,2,2))
            check = lambda s: wall(s) and command(s)
        elif expect == "roster":
            check = lambda s: wall(s) and roster(s)
        else:
            check = {"empty": empty, "save": picker(0,"SAVE"), "greeting": greeting, "returning": returning}[expect]
        collect(name, key, 6 if key is None else 3 if isinstance(expect,int) or expect == "save" else 2, check)
