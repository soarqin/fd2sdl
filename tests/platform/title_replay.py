"""标题读键点和原版 320×200 显存帧的 RGBA 摘要，按高亮行编号排列。"""

TITLE_HASHES = {
    "fd2": (
        "0a62bd8ee8629afbdfda8edd610985aaeaae00e711de8db89a3f7921b5847be6",
        "03620ba98402eb48811da66c232f67636ff0fb4a0119b2b5d397a8fa976a355c",
        "afd2876837e862f78caac3fc2e3d9d262ad6cfa1835c43ea1f635aeab8b5c87e",
    ),
    "empty": (
        "47bdff75b798b27af71629ae2707ae8ccd56596049e2287bd65394014ae5bb7f",
        "14dc3aaf568f336c79b151857bfc6d7a15c5ecb1ab1c6aedcdb79cb4074cdaa0",
        "d4454b26a5847964b306afc14ce3042ea5f3e5e7e6055814d719d9606bef17d4",
        "2d5f1b66512b6a98d454b93698c0d28138ed6d85133aac07cbf806bcf3b719b7",
    ),
    "with-save": (
        "fd8e0f4d67f512d8c55558ea165f62ed172d3dd5038118c53bc07b6ab92703a2",
        "18cc42a11d016e363c99473c7bada69bea9e1d940e421326c0d70371dfac8595",
        "016494df304f36f62e5381a42d4f6e63cdec92ae40806a74baeea18c61b13c6b",
        "4d5c9f71a807804e258711fba90a29d2d227631539f26009964466ab158e91e2",
    ),
}


def title_steps(case):
    if case == "fd2":
        return "title/0=DOWN title/1=UP title/0=UP title/2=DOWN title/0=ESC title/0=END".split()
    steps = "title/0=UP title/3=DOWN title/0=DOWN title/1=DOWN".split()
    if case == "empty":
        return steps + "title/2=ENTER title/2=SPACE title/2=ESC title/2=UP title/1=UP title/0=END".split()
    return steps + ["title/2=END"]
