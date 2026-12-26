"""Windows 实窗默认保持显示状态。显式请求的临时显示需求在原线程撤销。"""
from contextlib import contextmanager, nullcontext
import ctypes
import os
import sys
import threading
import time
from types import SimpleNamespace
import uuid


ES_CONTINUOUS = 0x80000000
REQUIRED_FLAGS = ES_CONTINUOUS | 0x01 | 0x02
# 仅注销失败的致命错误路径：native可能仍借用callback，进程退出前不能释放。
# 该路径使ON先验失败、不进入测试body；不重试或另建通知服务。
_unreleased_notifications = []


def _error(error):
    return {"type": type(error).__name__, "message": str(error)}


def _display_snapshot():
    # 延迟绑定：模块导入、Linux与fake-API纯测试均不调用WinDLL/显示API。
    from ctypes import wintypes

    class GUID(ctypes.Structure):
        _fields_ = [("a", ctypes.c_uint32), ("b", ctypes.c_uint16),
                    ("c", ctypes.c_uint16), ("d", ctypes.c_ubyte * 8)]

    class SETTING(ctypes.Structure):
        _fields_ = [("guid", GUID), ("length", ctypes.c_uint32), ("data", ctypes.c_ubyte * 4)]

    callback_type = ctypes.WINFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p,
                                      ctypes.c_uint32, ctypes.c_void_p)

    class SUBSCRIBE(ctypes.Structure):
        _fields_ = [("callback", callback_type), ("context", ctypes.c_void_p)]

    power = ctypes.WinDLL("powrprof.dll", use_last_error=True)
    power.PowerSettingRegisterNotification.argtypes = [ctypes.POINTER(GUID), ctypes.c_uint32,
        ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    power.PowerSettingRegisterNotification.restype = ctypes.c_uint32
    power.PowerSettingUnregisterNotification.argtypes = [ctypes.c_void_p]
    power.PowerSettingUnregisterNotification.restype = ctypes.c_uint32
    kernel = ctypes.WinDLL("kernel32.dll", use_last_error=True)
    kernel.ProcessIdToSessionId.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
    kernel.ProcessIdToSessionId.restype = wintypes.BOOL
    kernel.WTSGetActiveConsoleSessionId.restype = ctypes.c_uint32
    user = ctypes.WinDLL("user32.dll", use_last_error=True)
    user.GetSystemMetrics.argtypes = [ctypes.c_int]
    user.GetSystemMetrics.restype = ctypes.c_int

    def query(text):
        expected = uuid.UUID(text)
        guid = GUID.from_buffer_copy(expected.bytes_le)
        events, ready, lock = [], threading.Event(), threading.Lock()

        def notify(context, kind, pointer):
            row = {"type": int(kind)}
            try:
                if kind != 0x8013 or not pointer:
                    raise ValueError("显示通知type/pointer无效")
                value = ctypes.cast(pointer, ctypes.POINTER(SETTING)).contents
                if bytes(value.guid) != expected.bytes_le or value.length != 4:
                    raise ValueError("显示通知GUID/length无效")
                state = int.from_bytes(bytes(value.data), "little")
                if state not in (0, 1, 2):
                    raise ValueError("未知显示状态")
                row["state"] = state
            except Exception as error:
                row["error"] = _error(error)
            with lock:
                events.append(row)
            ready.set()
            return 0

        callback = callback_type(notify)
        recipient = SUBSCRIBE(callback, None)
        handle = ctypes.c_void_p()
        result = {"guid": text, "timeout_ms": 5000}
        try:
            result["register_code"] = int(power.PowerSettingRegisterNotification(
                ctypes.byref(guid), 2, ctypes.byref(recipient), ctypes.byref(handle)))
            if result["register_code"] == 0:
                ready.wait(5)
        finally:
            try:
                result["unregister_code"] = (int(power.PowerSettingUnregisterNotification(handle))
                                              if handle.value else None)
            finally:
                if handle.value and result.get("unregister_code") != 0:
                    _unreleased_notifications.append((callback, recipient, handle, power))
        # 成功注销后才释放callback；失败引用保留至本进程退出，不冒称已解除。
        with lock:
            result["events"] = list(events)
        valid = [row["state"] for row in result["events"] if "state" in row]
        result["state"] = valid[-1] if valid else None
        result["ok"] = (result["register_code"] == result["unregister_code"] == 0 and bool(valid)
                        and not any("error" in row for row in result["events"]))
        return result

    session = ctypes.c_uint32()
    session_ok = bool(kernel.ProcessIdToSessionId(os.getpid(), ctypes.byref(session)))
    active = int(kernel.WTSGetActiveConsoleSessionId())
    return {"session_query_ok": session_ok, "process_session_id": session.value if session_ok else None,
        "active_console_session_id": active,
        "same_as_active_console": session_ok and active != 0xffffffff and session.value == active,
        "SM_REMOTESESSION": int(user.GetSystemMetrics(0x1000)),
        "console_display": query("6fe69556-704a-47a0-8f24-c28d936fda47"),
        "session_display": query("2b84c20e-ad23-4ddf-93db-05ffbd7efca5")}


def _set_execution_state(flags):
    kernel = ctypes.WinDLL("kernel32.dll", use_last_error=True)
    kernel.SetThreadExecutionState.argtypes = [ctypes.c_uint32]
    kernel.SetThreadExecutionState.restype = ctypes.c_uint32
    ctypes.set_last_error(0)
    result = int(kernel.SetThreadExecutionState(flags))
    return {"return_value": result, "last_error": int(ctypes.get_last_error())}


def _input_desktop():
    from ctypes import wintypes
    user = ctypes.WinDLL("user32.dll", use_last_error=True)
    user.OpenInputDesktop.argtypes = [ctypes.c_uint32, wintypes.BOOL, ctypes.c_uint32]
    user.OpenInputDesktop.restype = ctypes.c_void_p
    user.GetUserObjectInformationW.argtypes = [ctypes.c_void_p, ctypes.c_int,
        ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
    user.GetUserObjectInformationW.restype = wintypes.BOOL
    user.CloseDesktop.argtypes = [ctypes.c_void_p]
    user.CloseDesktop.restype = wintypes.BOOL
    handle = user.OpenInputDesktop(0, False, 1)  # DESKTOP_READOBJECTS，只读查询。
    if not handle:
        return {"ok": False, "open_error": ctypes.get_last_error()}
    result = {"ok": False}
    try:
        name, needed = ctypes.create_unicode_buffer(256), ctypes.c_uint32()
        valid = bool(user.GetUserObjectInformationW(handle, 2, name,
            ctypes.sizeof(name), ctypes.byref(needed)))
        result.update(query_ok=valid, name=name.value if valid else None,
                      query_error=ctypes.get_last_error() if not valid else 0)
    finally:
        result["closed"] = bool(user.CloseDesktop(handle))
    result["ok"] = result.get("query_ok") is True and result["closed"] and result["name"] == "Default"
    return result


def display_restored(record):
    """旧收据需要有撤销记录。只读检查必须明确没有申请显示需求。"""
    if record.get("status") == "preserved":
        return (record.get("hold_display") is False and record.get("separate_wake_API_called") is False
                and record.get("requested") is False and record.get("acquired") is False
                and record.get("powerplan_changed") is False and record.get("wake_requested") is False
                and record.get("input_desktop", {}).get("ok") is True)
    return record.get("released") is True


def _windows_calls():
    return SimpleNamespace(snapshot=_display_snapshot, set_state=_set_execution_state,
        desktop=_input_desktop, thread_id=threading.get_native_id)


def _on(snapshot):
    return (snapshot.get("session_query_ok") is True and
        snapshot.get("same_as_active_console") is True and snapshot.get("SM_REMOTESESSION") == 0 and
        all(snapshot.get(key, {}).get("ok") is True and snapshot[key].get("state") == 1
            for key in ("console_display", "session_display")))


@contextmanager
def windows_display_requirement(record, *, hold_display=False, power_journal=None):
    """只检查活动桌面。显式保持显示时，先清理本轮窗口，再同线程撤销需求。"""
    record.update(platform=sys.platform, requested=False, acquired=False, released=False,
        status="not_applicable", powerplan_changed=False, separate_wake_API_called=False,
        wake_requested=False, hold_display=hold_display)
    if not hold_display and power_journal is not None:
        raise ValueError("临时电源方案需要显式保持显示")
    if sys.platform != "win32":
        yield record
        return
    api = _windows_calls()
    owner = api.thread_id()
    record.update(status="checking", pid=os.getpid(), owner_thread_id=owner)
    previous = None
    try:
        if power_journal is not None:
            from fd2_display_power import recover_video_idle
            recover_video_idle(record.setdefault("power", {}), power_journal)
        before = api.snapshot()
        record["before"] = before
        interactive = (before.get("session_query_ok") is True and
            before.get("same_as_active_console") is True and before.get("SM_REMOTESESSION") == 0)
        notifications = all(before.get(key, {}).get("ok") is True
                            for key in ("console_display", "session_display"))
        if not interactive or (hold_display and not notifications):
            record["status"] = "blocked_environment"
            raise RuntimeError("非活动console或显示通知无效；未启动窗口")
        record["input_desktop"] = api.desktop()
        if record["input_desktop"].get("ok") is not True:
            record["status"] = "blocked_environment"
            raise RuntimeError("活动输入桌面不可用或未解锁；未启动窗口")
    except BaseException as error:
        record["preflight_error"] = _error(error)
        raise
    if not hold_display:
        record["status"] = "preserved"
        try:
            yield record
        except BaseException as error:
            record["body_error"] = _error(error)
            raise
        return
    try:
        record["wake_requested"] = not _on(before)
        record["requested"] = True
        record["acquire"] = {"flags": REQUIRED_FLAGS, "thread_id": owner,
                             "time_ns": time.monotonic_ns()}
        acquired = api.set_state(REQUIRED_FLAGS)
        record["acquire"].update(acquired)
        if not acquired["return_value"]:
            raise RuntimeError("SetThreadExecutionState申请失败")
        previous = acquired["return_value"]
        record.update(acquired=True, status="held", previous_state=previous)
    except BaseException as error:
        if record["status"] != "blocked_environment":
            record["status"] = "failed"
        record["acquire_error"] = _error(error)
        raise
    body_error = None
    try:
        if record["wake_requested"]:
            # 有界的一次申请后核验；不循环唤醒，不向游戏或前台投键。
            record["after_wake"] = api.snapshot()
            if not _on(record["after_wake"]):
                raise RuntimeError("申请显示需求后仍未确认开启，停止实窗测试")
            record["desktop_after_wake"] = api.desktop()
            if record["desktop_after_wake"].get("ok") is not True:
                raise RuntimeError("主动点亮后活动输入桌面不可用；未启动窗口")
        power_scope = nullcontext()
        if power_journal is not None:
            from fd2_display_power import temporary_video_idle
            record["before_power"] = api.snapshot()
            record["desktop_before_power"] = api.desktop()
            if not _on(record["before_power"]) or record["desktop_before_power"].get("ok") is not True:
                raise RuntimeError("临时电源副本前显示或Default桌面未确认；未修改方案")
            power_scope = temporary_video_idle(record["power"], power_journal)
        with power_scope:
            yield record
    except BaseException as error:
        body_error = error
        record["body_error"] = _error(error)
        raise
    finally:
        record["powerplan_changed"] = record.get("power", {}).get("changed", False)
        release_error = None
        try:
            current = api.thread_id()
            record["release"] = {"flags": previous | ES_CONTINUOUS, "thread_id": current,
                                 "time_ns": time.monotonic_ns()}
            if current != owner:
                raise RuntimeError("显示需求必须在取得它的同一线程撤销")
            released = api.set_state(previous | ES_CONTINUOUS)
            record["release"].update(released)
            if not released["return_value"]:
                raise RuntimeError("SetThreadExecutionState撤销失败")
            record["released"] = True
        except BaseException as error:
            release_error = error
            record["release_error"] = _error(error)
        record["status"] = "released" if body_error is None and release_error is None else "failed"
        if release_error is not None and body_error is None:
            raise release_error
