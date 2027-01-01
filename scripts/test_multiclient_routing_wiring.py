"""Each companion client gets its own replies (#1917, Epic W #1891).

MultiSerialInterface sends a reply-coded frame only to the reply target, and a
push code (0x80-0xBF) to every client. That holds only while MyMesh keeps the
target right, which a later edit could quietly undo:
- a frame written from a mesh callback (outside the command handler and the
  stream drains) must use a PUSH code, since no client asked for it;
- each command aims its replies at its sender before it is handled;
- each stream records the client that started it, and its drain replies there;
- a connecting client ends only the streams it owns;
- a signing session belongs to the client that started it;
- the message-request notices, which carry a reply code, go through
  writeIntroNotice to the clients that opted in, and a connecting client ends
  only its own opt-in (#2924);
- what a client had going ends when it leaves, and a Wi-Fi client that replaces
  another inherits nothing from it (#1891).

Run: python scripts/test_multiclient_routing_wiring.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MESH = "examples/companion_radio/MyMesh.cpp"
WIFI = "src/helpers/esp32/SerialWifiInterface.cpp"
LINK = "src/helpers/esp32/WifiLink.cpp"

# Functions that run only inside a command's handling or a stream's drain, so
# their replies already go to the right client.
REPLY_CONTEXT = {
    "handleCmdFrame", "handleOffbandConfigCmd", "writeOffbandConfigScalar",
    "writeOKFrame", "writeErrFrame", "writeDisabledFrame", "writeContactRespFrame",
    "offbandStreamDrain", "blockListDrain", "caplogDrain", "checkSerialInterface",
    "addContactAndRelease",   # writes OK only for AddReply::Ok; see add_reply_failures
}
WRITE = re.compile(r"_serial->writeFrame\(|\bwriteOKFrame\(|\bwriteErrFrame\(|\bwriteDisabledFrame\(")

# (stream-start statement, owner field)
STREAMS = (
    (r"_iter_started\s*=\s*true;", "_iter_owner"),
    (r"_blk_listing\s*=\s*true;", "_blk_owner"),
    (r"_caplog_streaming\s*=\s*true;", "_caplog_owner"),
    (r"_ob_stream\s*=\s*OB_STREAM_VIEW;", "_ob_owner"),
    (r"_ob_stream\s*=\s*OB_STREAM_BROKERS;", "_ob_owner"),
)
# (drain call, owner it must target)
DRAINS = (
    ("offbandStreamDrain();", "_ob_owner"),
    ("blockListDrain();", "_blk_owner"),
    ("caplogDrain();", "_caplog_owner"),
)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def functions(code, cls="MyMesh"):
    """{name: body} for each top-level function definition of the class."""
    out = {}
    heads = list(re.finditer(r"^[\w:<>\*&\s]*?\b%s::(\w+)\s*\([^;{]*\)\s*(?:const\s*)?\{" % cls, code, re.M))
    for i, m in enumerate(heads):
        end = heads[i + 1].start() if i + 1 < len(heads) else len(code)
        out.setdefault(m.group(1), "")
        out[m.group(1)] += code[m.end():end]
    return out


def callback_failures(fns):
    out = []
    for name, body in fns.items():
        if name in REPLY_CONTEXT or not WRITE.search(body):
            continue
        if re.search(r"\bwrite(OK|Err|Disabled)Frame\(", body):
            out.append("MyMesh::%s writes an OK/ERR reply outside a command; no client asked for it" % name)
        if re.search(r"\bRESP_CODE_\w+", body) and not re.search(r"\bPUSH_CODE_\w+", body):
            out.append("MyMesh::%s writes a RESP_CODE frame outside a command; it must be a PUSH_CODE" % name)
    return out


NOTICE = re.compile(r"\bOFFBAND_UI_INTRO_(?:HELD|REVOKED|INBOUND)\b")


def notice_failures(fns):
    """The message-request notices reach every client that opted in, and no other (#2924)."""
    out = []
    seen = 0
    for name, body in fns.items():
        if NOTICE.search(body):
            seen += 1
            if "_serial->writeFrame(" in body or "writeIntroNotice(" not in body:
                out.append("MyMesh::%s sends an introduction notice as a reply; use writeIntroNotice" % name)
        if "_serial->writeFrameTo(" in body and name != "writeIntroNotice":
            out.append("MyMesh::%s calls writeFrameTo; only writeIntroNotice picks its clients" % name)
    if not seen:
        out.append("no introduction notice found; this check no longer sees them")
    app_start = re.search(r"CMD_APP_START\s*&&.*?RESP_CODE_SELF_INFO", fns.get("handleCmdFrame", ""), re.S)
    if not app_start or "_intro_clients.set(_cmd_src, false);" not in app_start.group(0):
        out.append("CMD_APP_START does not end the connecting client's own notice opt-in")
    if not re.search(r"_intro_clients\.prune\(.*?isSourceConnected\(source\)", fns.get("loop", ""), re.S):
        out.append("loop does not drop the notice opt-in of a client that left")
    return out


def add_reply_failures(fns):
    """addContactAndRelease(..., AddReply::Ok) answers a client's add, so only a command may ask for it."""
    out = []
    for name, body in fns.items():
        if name != "handleCmdFrame" and re.search(r"addContactAndRelease\([^;]*AddReply::Ok\b", body):
            out.append("MyMesh::%s asks addContactAndRelease for an OK reply outside a command" % name)
    return out


def stream_failures(code):
    out = []
    for start, owner in STREAMS:
        for m in re.finditer(start, code):
            after = code[m.end():m.end() + 160]
            if not re.search(r"%s\s*=\s*_cmd_src\s*;" % owner, after):
                out.append("%s is set without recording %s = _cmd_src" % (start.replace("\\s*", " "), owner))
    return out


def dispatch_failures(fns):
    out = []
    body = fns.get("checkSerialInterface", "")
    if not re.search(r"_cmd_src\s*=\s*_serial->lastSource\(\)\s*;\s*_serial->setReplyTarget\(_cmd_src\)\s*;\s*handleCmdFrame\(",
                     body):
        out.append("checkSerialInterface does not aim replies at the command's sender before handleCmdFrame")
    for call, owner in DRAINS:
        if not re.search(r"_serial->setReplyTarget\(%s\)\s*;\s*%s" % (owner, re.escape(call)), body):
            out.append("checkSerialInterface calls %s without setReplyTarget(%s) just before" % (call, owner))
    if not re.search(r"_iter_started[^{]*\{\s*_serial->setReplyTarget\(_iter_owner\)\s*;", body):
        out.append("the contact drain in checkSerialInterface does not setReplyTarget(_iter_owner) first")
    # A drain waits on its own client's transport only, or a slow client stalls it.
    for flag, owner in (("_ob_stream", "_ob_owner"), ("_blk_listing", "_blk_owner"),
                        ("_caplog_streaming", "_caplog_owner"), ("_iter_started", "_iter_owner")):
        if not re.search(r"%s[^{]*&&\s*!_serial->isSourceWriteBusy\(%s\)" % (flag, owner), body):
            out.append("checkSerialInterface gates the %s drain on something other than isSourceWriteBusy(%s)"
                       % (flag, owner))
    if "_serial->isWriteBusy()" in body:
        out.append("checkSerialInterface asks isWriteBusy(): one slow client would stall every stream")
    return out


def alias_failures(code):
    """Every frame MyMesh writes must go through _serial, where the checks above see it."""
    out = []
    for m in re.finditer(r"([\w\]\)\.>-]*?)(->|\.)writeFrame\(", code):
        if m.group(1) != "_serial" or m.group(2) != "->":
            out.append("MyMesh writes a frame through '%s%s', not _serial->" % (m.group(1), m.group(2)))
    if re.search(r"BaseSerialInterface\s*\*\s*\w+\s*=", code):
        out.append("MyMesh copies _serial into a local pointer; write through _serial so the checks see it")
    return out


def app_start_failures(fns):
    out = []
    body = fns.get("handleCmdFrame", "")
    m = re.search(r"CMD_APP_START\s*&&.*?RESP_CODE_SELF_INFO", body, re.S)
    block = m.group(0) if m else ""
    if not block:
        return ["handleCmdFrame: CMD_APP_START block not found"]
    for flag, owner, cut in (("_iter_started", "_iter_owner", "_iter_cut"),
                             ("_blk_listing", "_blk_owner", "_blk_cut"),
                             ("_caplog_streaming", "_caplog_owner", "_caplog_cut")):
        if not re.search(r"if\s*\(\s*ownedByCaller\(%s\)\s*&&\s*\(\s*%s\s*\|\|" % (owner, flag), block):
            out.append("CMD_APP_START ends %s without checking ownedByCaller(%s)" % (flag, owner))
        if "%s.take(" % cut not in block:
            out.append("CMD_APP_START forgets the end owed to a client that left mid-stream (%s)" % cut)
    if "_ob_stream" in block and not re.search(r"if\s*\(\s*ownedByCaller\(_ob_owner\)\s*\)", block):
        out.append("CMD_APP_START ends the observer stream without checking ownedByCaller(_ob_owner)")
    if re.search(r"\}\s*_iter_started\s*=\s*false;", block):
        out.append("CMD_APP_START stops the contact iterator outside its ownership check")
    return out


def sign_failures(fns):
    out = []
    body = fns.get("handleCmdFrame", "")
    if not re.search(r"CMD_SIGN_START\)\s*\{\s*_sign_owner\s*=\s*_cmd_src\s*;", body):
        out.append("CMD_SIGN_START does not record _sign_owner = _cmd_src")
    if not re.search(r"\(cmd_frame\[0\]\s*==\s*CMD_SIGN_DATA\s*\|\|\s*cmd_frame\[0\]\s*==\s*CMD_SIGN_FINISH\)\s*&&\s*sign_data\s*&&\s*!ownedByCaller\(_sign_owner\)",
                     body):
        out.append("CMD_SIGN_DATA / CMD_SIGN_FINISH are not refused for a client that doesn't own the session")
    # #1891: USB always says it is connected, so a session has to end another way too.
    if not re.search(r"CMD_SIGN_START\s*&&\s*sign_data\s*&&\s*!ownedByCaller\(_sign_owner\)[^{]*_sign_last_ms\)\s*<\s*SIGN_IDLE_MS",
                     body):
        out.append("an unfinished signing session keeps the other clients out for good")
    if not re.search(r"CMD_SIGN_DATA\s*&&\s*len\s*>\s*1\)\s*\{\s*_sign_last_ms\s*=\s*millis\(\)", body):
        out.append("CMD_SIGN_DATA does not restart the signing session's idle time")
    if not re.search(r"if\s*\(sign_data\s*&&\s*ownedByCaller\(_sign_owner\)\)\s*\{\s*free\(sign_data\);\s*sign_data\s*=\s*NULL;",
                     body):
        out.append("CMD_APP_START does not end the connecting client's own signing session")
    return out


def left_failures(fns):
    """A stream ends when its client leaves, so it can't refuse another client's request (#1891)."""
    out = []
    body = fns.get("endStreamsOfClientsThatLeft", "")
    for flag, owner, cut in (("_iter_started", "_iter_owner", "_iter_cut"),
                             ("_blk_listing", "_blk_owner", "_blk_cut"),
                             ("_caplog_streaming", "_caplog_owner", "_caplog_cut"),
                             ("_ob_stream != OB_STREAM_NONE", "_ob_owner", "_ob_cut")):
        m = re.search(r"if\s*\(%s\s*&&\s*!_serial->isSourceConnected\(%s\)\)\s*\{([^}]*)\}" % (flag, owner), body)
        if not m:
            out.append("a stream goes on after its client left (%s)" % owner)
        elif "%s.mark(" % cut not in m.group(1):
            out.append("a client that left mid-stream is owed no end (%s)" % cut)
    if not re.search(r"endStreamsOfClientsThatLeft\(\)", fns.get("loop", "")):
        out.append("loop does not end the streams of a client that left")
    return out


def wifi_client_failures(text):
    """What was meant for one Wi-Fi client never reaches the next (#1891)."""
    out = []
    fns = functions(strip_comments(text), "SerialWifiInterface")
    if "clearBuffers();" not in fns.get("dropClient", ""):
        out.append("dropClient leaves the old client's frames queued for the next one")
    recv = fns.get("checkRecvFrame", "")
    if not re.search(r"replaced\s*=\s*deviceConnected;\s*dropClient\(\);\s*client\s*=\s*newClient;\s*if\s*\(replaced\)\s*return 0;",
                     recv):
        out.append("a client that replaces another is never seen as a disconnect")
    if re.search(r"deviceConnected\s*=\s*false", recv):
        out.append("checkRecvFrame ends a client without dropClient, so its frames stay queued")
    if not re.search(r"return\s+deviceConnected\s*&&\s*send_queue_len\s*>=\s*FRAME_QUEUE_SIZE;", fns.get("isWriteBusy", "")):
        out.append("isWriteBusy does not say when the send queue is full")
    skip = re.search(r"\bbool skipBytes\(.*?\n\}", strip_comments(text), re.S)
    if not skip or not re.search(r"if\s*\(got\s*<=\s*0\)\s*return false;", skip.group(0)) or "client.read(" in recv:
        out.append("skipping a bad frame never ends if a read fails")
    if recv.count("if (!skipBytes(client, frame_length)) dropClient();") != 2:
        out.append("a client whose bad frame can't be read is kept")
    return out


def serve_failures(text):
    """An address is shown only while the server behind it is open (#1891)."""
    body = functions(strip_comments(text), "WifiLink").get("serveApps", "")
    if not re.search(r"_serving\s*=\s*_iface\.start\(", body) or re.search(r"_serving\s*=\s*(on|true)\s*;", body):
        return ["serveApps says it is listening without asking whether the server opened"]
    return []


def failures(mesh):
    code = strip_comments(mesh)
    fns = functions(code)
    return (callback_failures(fns) + stream_failures(code) + dispatch_failures(fns) +
            app_start_failures(fns) + sign_failures(fns) + alias_failures(code) +
            notice_failures(fns) + add_reply_failures(fns) + left_failures(fns))


def _real(path=MESH):
    return (ROOT / path).read_text(encoding="utf-8")


def test_the_real_tree_passes():
    got = failures(_real())
    assert not got, "\n".join(got)


def test_the_parser_sees_the_callbacks():
    fns = functions(strip_comments(_real()))
    for name in ("onContactPathUpdated", "queueMessage", "handleCmdFrame", "checkSerialInterface"):
        assert name in fns, name


def test_negative_a_callback_writing_a_resp_code_is_caught():
    bad = _real().replace("out_frame[0] = PUSH_CODE_PATH_UPDATED;", "out_frame[0] = RESP_CODE_OK;")
    assert any("onContactPathUpdated" in f and "RESP_CODE" in f for f in failures(bad))


def test_negative_a_callback_writing_ok_is_caught():
    bad = _real().replace("dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);\n}",
                          "dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);\n  writeOKFrame();\n}", 1)
    assert bad != _real()
    assert any("OK/ERR reply outside a command" in f for f in failures(bad))


def test_negative_a_stream_without_its_owner_is_caught():
    bad = _real().replace("_caplog_owner = _cmd_src;", "")
    assert any("_caplog_streaming" in f for f in failures(bad))


def test_negative_a_command_without_a_target_is_caught():
    bad = _real().replace("_serial->setReplyTarget(_cmd_src);", "")
    assert any("sender before handleCmdFrame" in f for f in failures(bad))


def test_negative_a_drain_without_a_target_is_caught():
    bad = _real().replace("_serial->setReplyTarget(_blk_owner);", "")
    assert any("blockListDrain" in f for f in failures(bad))


def test_negative_the_contact_drain_without_a_target_is_caught():
    bad = _real().replace("_serial->setReplyTarget(_iter_owner);", "")
    assert any("contact drain" in f for f in failures(bad))


def test_negative_a_drain_waiting_on_every_client_is_caught():
    bad = _real().replace("!_serial->isSourceWriteBusy(_caplog_owner)", "!_serial->isWriteBusy()")
    got = failures(bad)
    assert any("_caplog_streaming drain" in f for f in got), got
    assert any("one slow client would stall" in f for f in got), got


def test_negative_a_write_through_an_alias_is_caught():
    bad = _real().replace("void MyMesh::onContactPathUpdated(const ContactInfo &contact) {",
                          "void MyMesh::onContactPathUpdated(const ContactInfo &contact) {\n"
                          "  BaseSerialInterface* ser = _serial;\n  ser->writeFrame(out_frame, 1);", 1)
    assert bad != _real()
    got = failures(bad)
    assert any("through 'ser->'" in f for f in got), got
    assert any("local pointer" in f for f in got), got


def test_negative_app_start_ending_any_stream_is_caught():
    bad = _real().replace("if (ownedByCaller(_iter_owner) && (_iter_started ||", "if ((_iter_started ||")
    assert bad != _real()
    assert any("ends _iter_started" in f for f in failures(bad))


def test_negative_app_start_ending_the_observer_stream_is_caught():
    bad = _real().replace("if (ownedByCaller(_ob_owner)) {", "if (true) {")
    assert any("observer stream" in f for f in failures(bad))


def test_negative_sign_start_without_an_owner_is_caught():
    bad = _real().replace("_sign_owner = _cmd_src;", "")
    assert any("_sign_owner" in f for f in failures(bad))


def test_negative_sign_data_from_anyone_is_caught():
    bad = _real().replace("&& sign_data\n             && !ownedByCaller(_sign_owner)", "&& false")
    assert bad != _real()
    assert any("SIGN_DATA" in f for f in failures(bad))


def _broken(old, new, path=MESH, check=failures):
    bad = _real(path).replace(old, new, 1)
    assert bad != _real(path), "the line this test breaks is gone: %s" % old
    return check(bad)


def test_the_wifi_client_and_its_server_pass():
    assert wifi_client_failures(_real(WIFI)) == []
    assert serve_failures(_real(LINK)) == []


def test_negative_a_stream_outliving_its_client_is_caught():
    got = _broken("if (_iter_started && !_serial->isSourceConnected(_iter_owner))", "if (false)")
    assert any("goes on after its client left (_iter_owner)" in f for f in got), got
    got = _broken("  if (_serial != nullptr) endStreamsOfClientsThatLeft();\n", "")
    assert any("loop does not end the streams" in f for f in got), got


def test_negative_a_returning_client_left_waiting_is_caught():
    got = _broken("_blk_cut.mark(now);", "")
    assert any("owed no end (_blk_cut)" in f for f in got), got
    got = _broken("_iter_cut.take(millis(), STREAM_STALL_ABORT_MS)", "false")
    assert any("forgets the end owed" in f for f in got), got


def test_negative_a_signing_session_with_no_end_is_caught():
    got = _broken("&& (uint32_t)(millis() - _sign_last_ms) < SIGN_IDLE_MS", "")
    assert any("keeps the other clients out" in f for f in got), got
    got = _broken("if (sign_data && ownedByCaller(_sign_owner)) {", "if (false) {")
    assert any("own signing session" in f for f in got), got


def test_negative_frames_left_for_the_next_wifi_client_are_caught():
    got = _broken("  clearBuffers();   // what was queued", "  // what was queued", WIFI, wifi_client_failures)
    assert any("queued for the next one" in f for f in got), got


def test_negative_a_wifi_client_replaced_unseen_is_caught():
    got = _broken("    if (replaced) return 0;\n", "", WIFI, wifi_client_failures)
    assert any("never seen as a disconnect" in f for f in got), got


def test_negative_a_wifi_client_that_is_never_busy_is_caught():
    got = _broken("return deviceConnected && send_queue_len >= FRAME_QUEUE_SIZE;", "return false;", WIFI,
                  wifi_client_failures)
    assert any("send queue is full" in f for f in got), got


def test_negative_a_failed_read_while_skipping_a_frame_is_caught():
    got = _broken("    if (got <= 0) return false;\n", "", WIFI, wifi_client_failures)
    assert any("never ends if a read fails" in f for f in got), got
    got = _broken("if (!skipBytes(client, frame_length)) dropClient();", "skipBytes(client, frame_length);", WIFI,
                  wifi_client_failures)
    assert any("can't be read is kept" in f for f in got), got


def test_negative_an_address_with_no_server_is_caught():
    got = _broken("_serving = _iface.start(_port);", "_iface.start(_port);\n  _serving = true;", LINK, serve_failures)
    assert got


def test_negative_a_held_notice_sent_as_a_reply_is_caught():
    got = _broken("writeIntroNotice(6);", "_serial->writeFrame(out_frame, 6);")
    assert any("handleIntroReceipt sends an introduction notice as a reply" in f for f in got), got


def test_negative_an_inbound_notice_sent_as_a_reply_is_caught():
    # introOfferDrain also writes a PUSH_CODE, which used to hide its reply-coded frames.
    got = _broken("return writeIntroNotice(n) ?", "return _serial->writeFrame(out_frame, n) != 0 ?")
    assert any("introOfferDrain sends an introduction notice as a reply" in f for f in got), got


def test_negative_a_frame_to_a_chosen_client_elsewhere_is_caught():
    got = _broken("void MyMesh::onContactPathUpdated(const ContactInfo &contact) {",
                  "void MyMesh::onContactPathUpdated(const ContactInfo &contact) {\n"
                  "  _serial->writeFrameTo(0, out_frame, 1);")
    assert any("onContactPathUpdated calls writeFrameTo" in f for f in got), got


def test_negative_app_start_keeping_or_clearing_all_opt_ins_is_caught():
    got = _broken("    _intro_clients.set(_cmd_src, false);", "    _intro_clients = offband::ClientSet();")
    assert any("own notice opt-in" in f for f in got), got


def test_negative_a_client_that_left_keeping_its_opt_in_is_caught():
    got = _broken("_intro_clients.prune(", "_intro_clients.anyOf(")
    assert any("client that left" in f for f in got), got


def test_negative_an_ok_reply_for_an_add_made_on_the_radio_is_caught():
    got = _broken("AddIntent::Introduction, AddReply::PushContact", "AddIntent::Introduction, AddReply::Ok")
    assert any("OK reply outside a command" in f for f in got), got


if __name__ == "__main__":
    n_fail = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print("PASS %s" % name)
            except AssertionError as e:
                n_fail += 1
                print("FAIL %s: %s" % (name, e))
    print("\n%d failure(s)" % n_fail)
    sys.exit(1 if n_fail else 0)
