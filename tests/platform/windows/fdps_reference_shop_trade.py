"""用原版手工槽核对满栏、资金不足、拒绝报价和折价退款。"""
from struct import pack_into, unpack_from
import time

from PIL import Image

from fd2_save_checks import decode_save
from fdps.index_inputs import iter_resources
from fdps_record_dialogue_pages import captured_frames, fragment_pages
from fdps_reference_church_services import META, SLOT, STRIDE, grid, shop_art


def check_trade(fixture, written, install):
    initial, actual = decode_save(fixture), decode_save(written)
    third = SLOT + 2 * STRIDE
    expected = bytearray(initial[:-4])
    expected[SLOT:SLOT+META+10] = initial[third:third+META+10]
    items = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ITEM.DAT"]
    before, after = 115, 113
    price = lambda item: unpack_from("<H", items, 23*item+19)[0]
    refund = 3*price(before)//4 - price(after)
    assert refund == 107 and unpack_from("<I", expected, SLOT+META+2)[0] == 29
    assert expected[SLOT+10:SLOT+26] == bytes([64,2,64,before] + [0,180]*6)
    expected[SLOT+12:SLOT+26] = bytes([0,180]*6 + [64,after])
    for stat, offset in enumerate((1,5,3,7)):
        field = SLOT + 72 + 2*stat
        change = unpack_from("<h", items, 23*after+offset)[0] - unpack_from("<h", items, 23*before+offset)[0]
        pack_into("<h", expected, field, unpack_from("<h", expected, field)[0] + change)
    pack_into("<I", expected, SLOT+META+2, 29 + refund)
    stamp = SLOT + META - 16
    expected[stamp:stamp+16] = actual[stamp:stamp+16]
    assert actual[:-4] == expected, [(i,x,y) for i,(x,y) in enumerate(zip(actual,expected)) if x != y][:32]
    return {"old_armor":before, "new_armor":after, "refund":refund, "funds":29+refund,
            "stats":list(unpack_from("<4h", actual, SLOT+72))}


def wait_for_trade_choice(series, recording, originals):
    # 后续提示冻结输入前最后一帧的按钮。在同一按钮刚换相时发键，提示仍按整窗验收。
    region = (458,206,558,254)
    poses = set()
    for path in originals.values():
        with Image.open(recording / path) as image:
            poses.add(image.convert("RGB").crop(region).tobytes())
    wanted, = poses
    other = False
    with (series / "frames.jsonl").open("rb") as index:
        for row, frame, _ in captured_frames(series, index, 0, time.monotonic()+5):
            if frame.crop(region).tobytes() != wanted:
                other = True
            elif other:
                return row["file"]
    raise AssertionError(("trade-in buttons did not reach original input phase", series))


# 每个按键分别投递到 DOSBox-X 和 SDL 的窗口；无键行等待原版自行退回。
ROUTE = [
    ("church-sign", "RIGHT", "FDPS village selection=2", 2, "BEEP"),
    ("item-sign", "RIGHT", "FDPS village selection=3", 3, "BEEP"),
    ("item-shop", "ENTER", "FDPS item shop ITEM.CEL selection=0", "commands", None),
    ("buy-command", "RIGHT", "FDPS shop command selection=1", "commands", "BEEP"),
    ("item-offers", "ENTER", "FDPS shop stock group=0 offers=2", "stock", None),
    ("choose-holder", "ENTER", "FDPS shop offer item=180", "roster", None),
    ("full-bag", "ENTER", "FDPS shop notice fragment=506", (506,131), None),
    ("full-key-return", "A", "FDPS shop purchase finished group=0", "stock", None),
    ("choose-again", "ENTER", "FDPS shop offer item=180", "roster", None),
    ("empty-holder", "RIGHT", "FDPS shop member selection=1", "roster", "BEEP"),
    ("short-one", "ENTER", "FDPS shop notice fragment=531", (531,131), None),
    ("short-timeout", None, "FDPS shop purchase finished group=0", "stock", None),
    ("close-stock", "ESC", None, "commands", None),
    ("sell-command", "RIGHT", "FDPS shop command selection=2", "commands", "BEEP"),
    ("sell-roster", "ENTER", "FDPS shop sale roster", "roster", None),
    ("empty-seller", "ENTER", "FDPS shop notice fragment=507", (507,131), None),
    ("empty-key-return", "S", "FDPS shop sale roster", "roster", None),
    ("close-sale", "ESC", "FDPS shop returned selection=2", "commands", None),
    ("give-command", "RIGHT", "FDPS shop command selection=3", "commands", "BEEP"),
    ("give-roster", "ENTER", "FDPS shop transfer roster", "roster", None),
    ("give-sender", "LEFT", "FDPS shop member selection=0", "roster", "BEEP"),
    ("give-items", "ENTER", "FDPS shop transfer inventory member=0 slot=0", "items", "OPWIN1"),
    ("give-potion", "UP", "FDPS shop transfer inventory member=0 slot=7", "items", "BEEP"),
    ("give-question", "ENTER", "FDPS shop transfer question", (509,131), "OPWIN1"),
    ("give-recipient", None, "FDPS shop transfer recipient=0", "roster", None),
    ("full-recipient", "ENTER", "FDPS shop notice fragment=506", (506,131), None),
    ("recipient-timeout", None, "FDPS shop transfer roster", "roster", None),
    ("close-give", "ESC", "FDPS shop returned selection=3", "commands", None),
    ("leave-item", "ESC", "FDPS village VILLAGE.CEL selection=3", 3, None),
    ("weapon-sign", "RIGHT", "FDPS village selection=4", 4, "BEEP"),
    ("weapon-shop", "ENTER", "FDPS weapon shop WEAPON.CEL selection=0", "commands", None),
    ("gear-command", "RIGHT", "FDPS shop command selection=1", "commands", "BEEP"),
    ("gear-offers", "ENTER", "FDPS shop stock group=1 offers=4", "stock", None),
    ("sword-buyer", "ENTER", "FDPS shop offer item=2", "gear", None),
    ("exchange-sword", "ENTER", "FDPS shop trade-in member=0 item=2", (502,131,2), None),
    ("keep-sword", "RIGHT", None, (502,131,2), None),
    ("full-with-sword", "ENTER", "FDPS shop notice fragment=506", (506,169), None),
    ("keep-return", "A", "FDPS shop purchase finished group=1", "stock", None),
    ("sword-again", "ENTER", "FDPS shop offer item=2", "gear", None),
    ("exchange-again", "ENTER", "FDPS shop trade-in member=0 item=2", (502,131,2), None),
    ("short-exchange", "ENTER", "FDPS shop notice fragment=531", (531,169), None),
    ("short-key-return", "LEFT", "FDPS shop purchase finished group=1", "stock", None),
    ("armor-offer", "RIGHT", None, "stock", "BEEP"),
    ("armor-buyer", "ENTER", "FDPS shop offer item=113", "gear", None),
    ("exchange-armor", "ENTER", "FDPS shop trade-in member=0 item=115", (502,131,115), None),
    ("refund-quote", "ENTER", "FDPS shop quote member=0 price=-107", (505,169), None),
    ("decline-refund", "RIGHT", None, (505,169), None),
    ("cancel-refund", "ENTER", "FDPS shop trade canceled", "stock", None),
    ("armor-again", "ENTER", "FDPS shop offer item=113", "gear", None),
    ("exchange-final", "ENTER", "FDPS shop trade-in member=0 item=115", (502,131,115), None),
    ("refund-final", "ENTER", "FDPS shop quote member=0 price=-107", (505,169), None),
    ("refund-written", "ENTER", "FDPS shop purchase finished group=1", "stock", "INCOM"),
    ("close-gear", "ESC", None, "commands", None),
    ("leave-weapon", "ESC", "FDPS village VILLAGE.CEL selection=4", 4, None),
    ("gate", "RIGHT", "FDPS village selection=0", 0, "BEEP"),
    ("tavern-return", "RIGHT", "FDPS village selection=1", 1, "BEEP"),
    ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0", "greeting", None),
    ("save-command", "RIGHT", "FDPS shop command selection=1", "greeting", "BEEP"),
    ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0", "save", None),
    ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1", "save", "SURE"),
    ("return-from-save", "ESC", "FDPS shop commands restored selection=1", "returning", None),
]


def record_trade(collect, images, rgb, landscape, matches, greeting, returning, picker, page, common):
    art = shop_art(images, rgb, matches)
    base = [(x,y) for x in range(0,25,2) for y in (9,10,11,12)]
    checks = {
        "commands": art("COMMAND", 36, (169,106), grid(24,24,2,2)),
        "roster": art("COMMAND", 42, (12,147), base),
        "gear": art("COMMAND", 42, (10,151), base),
        "stock": art("COMMAND", 41, (103,132), grid(16,8,1,1)),
        "items": art("COMMAND", 33, (155,56), grid(24,24,2,2)),
        "greeting": greeting, "returning": returning, "save": picker(0,"SAVE"),
    }
    shop = "ITEM"
    for name, key, _, expect, _ in ROUTE:
        if name == "weapon-shop":
            shop = "WEAPON"
        if isinstance(expect, int):
            sign = art("CANBAN", expect, (3,174), grid(72,24,3,3))
            check = lambda screen: matches(screen, landscape) and sign(screen)
        elif isinstance(expect, tuple):
            fragment, top, *old_item = expect
            names = {0xfffc: next(fragment_pages(common, 7 if fragment == 507 else 1)),
                     0xfffb: next(fragment_pages(common, 201 + (old_item[0] if old_item else 180))),
                     0xfffa: [1,0,7]}
            words = [glyph for word in next(fragment_pages(common, fragment)) for glyph in names.get(word,(word,))]
            check = page(words, backdrop=False, top=top)
        elif expect in ("items","save","greeting","returning"):
            check = checks[expect]
        else:
            wall = art(shop, 0, (0,0), grid(320,96,13,11))
            check = lambda screen: wall(screen) and checks[expect](screen)
        seconds = 6 if key is None else 1.0 if isinstance(expect, tuple) else 2
        collect(name, key, seconds, check)
