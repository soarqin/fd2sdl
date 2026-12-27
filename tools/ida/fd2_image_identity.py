"""仅供读集未涉及两次修订的局部对照使用。整机和当前覆盖统计仍只收当前程序。"""
from hashlib import sha256


def verified_digest(image):
    # 历史镜像与当前镜像只在 0x1e548（成长）和 0x24837（招募）不同。
    value = sha256(image).hexdigest()
    if value not in ("8c40cac1a4eb947007740c90a4bae8acdb49b3922a58f565eda0454bf4d238d1",
                     "91d92462c78e261c291fb367b800710b26cef3ae445777195ae10324a9bcc4d2"):
        raise ValueError("FD2 relocated image SHA256 mismatch")
    return value
