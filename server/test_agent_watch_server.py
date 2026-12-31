#!/usr/bin/env python3
"""Real HTTP + negative tests for server/agent_watch_server.py v2.0."""
import concurrent.futures
import json
import os
import socket
import stat
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import agent_watch_server as srv  # noqa: E402


def req(url: str, method: str = "GET", body=None, token: str = None):
    data = None
    headers = {}
    if body is not None:
        data = body.encode("utf-8") if isinstance(body, str) else json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    elif method == "POST":
        data = b""
    if token is not None:
        headers["Authorization"] = f"Bearer {token}"
    r = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(r, timeout=5) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read().decode("utf-8"))


def wait_for(predicate, timeout_s: float = 3.0):
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        val = predicate()
        if val:
            return val
        time.sleep(0.05)
    raise AssertionError("timed out waiting for async condition")


def main():
    # Wildcard + SSRF outbound URL guards
    for bad_host in ("0.0.0.0", "::", "0:0:0:0:0:0:0:0", "", "*"):
        assert srv.is_wildcard_host(bad_host), f"expected wildcard refusal for {bad_host!r}"
    assert not srv.is_wildcard_host("127.0.0.1")
    assert srv.is_safe_outbound_url("http://127.0.0.1:8080/agent")
    assert srv.is_safe_outbound_url("https://agent.example.com/hook")
    for bad_url in (
        "file:///etc/passwd",
        "http://169.254.169.254/latest/meta-data/",
        "http://[::ffff:169.254.169.254]/latest/meta-data/",
        "http://user:pass@127.0.0.1:8080/hook",
        "http://0.0.0.0:8080/",
        "ftp://127.0.0.1/x",
        "",
    ):
        assert not srv.is_safe_outbound_url(bad_url), f"should block {bad_url!r}"

    # Transliteration + parse_cmd + legacy config migration
    assert srv.sanitize_ascii("¿Hola, niño? — café") == "?Hola, nino? - cafe"
    custom_cfg = srv.deep_merge(
        srv.DEFAULT_CONFIG,
        {
            "server": {"label": "LAB"},
            "ops": {
                "HOST": {"type": "tcp_probe", "targets": []},
                "CRON": {"type": "systemd_failed"},
                "CUSTOM": {"type": "static", "text": "READY CUSTOM"},
                "bad!": {"type": "static", "text": "NO"},
                "PING": {"type": "static", "text": "NO OVERRIDE"},
                "APPROVE": {"type": "static", "text": "NO OVERRIDE"},
            },
        },
    )
    custom_cfg["ops"] = srv.normalize_ops(custom_cfg["ops"])
    allowed = srv.allowlist_for(custom_cfg)
    assert {"PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM"} == allowed
    assert srv.parse_cmd('{"cmd":"ASK:what time is it"}', allowed) == ("ASK:what time is it", "what time is it")
    assert srv.parse_cmd('{"cmd":"ask:Hello \\"Agent\\""}', allowed) == ('ASK:Hello "Agent"', 'Hello "Agent"')
    assert srv.parse_cmd('{"cmd":"APPROVE:12"}', allowed) == ("APPROVE:12", None)
    assert srv.parse_cmd('{"cmd":"deny:9999"}', allowed) == ("DENY:9999", None)
    for bad_cmd in (
        "ASK:", "ASK:   ", "ASK:" + "A" * 45, "ASK:hi\nnow", "ASK:ñ",
        "rm -rf /", "SYNC", "UNKNOWN",
        "APPROVE:0", "APPROVE:10000", "DENY:1a", "APPROVE:",
    ):
        try:
            srv.parse_cmd(json.dumps({"cmd": bad_cmd}), allowed)
            raise AssertionError(f"should reject {bad_cmd!r}")
        except ValueError:
            pass
    assert srv.parse_cmd(json.dumps({"cmd": "ASK:" + "A" * 44}), allowed)[1] == "A" * 44

    with tempfile.TemporaryDirectory() as td:
        # Token 0600
        tok_path = os.path.join(td, "nested", "token")
        gen_tok = srv.load_or_create_token(tok_path)
        assert len(gen_tok) >= 24
        assert stat.S_IMODE(os.stat(tok_path).st_mode) == 0o600
        assert srv.load_or_create_token(tok_path) == gen_tok

        # Legacy v1 config migration ("llm" -> "agent.openai_chat")
        legacy_path = os.path.join(td, "legacy.json")
        with open(legacy_path, "w", encoding="utf-8") as f:
            json.dump({"llm": {"models": ["m-legacy"]}}, f)
        legacy_cfg = srv.load_config(legacy_path)
        assert legacy_cfg["agent"]["adapter"] == "openai_chat"
        assert legacy_cfg["agent"]["openai_chat"]["models"] == ["m-legacy"]

        # Safe OPS handlers
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.bind(("127.0.0.1", 0))
        sock.listen(1)
        tcp_port = sock.getsockname()[1]
        try:
            assert srv.run_op("HOST", {"type": "tcp_probe", "targets": [{"label": "SVC", "host": "127.0.0.1", "port": tcp_port, "timeout": 0.4}]}, 120) == "HOST SVC:ON"
        finally:
            sock.close()

        cron_file = os.path.join(td, "jobs.json")
        with open(cron_file, "w", encoding="utf-8") as f:
            json.dump({"jobs": [{"name": "ok-job", "enabled": True, "last_status": "ok"}, {"name": "bad-job", "enabled": True, "last_status": "error"}]}, f)
        assert srv.run_op("CRON", {"type": "cron_json", "path": cron_file}, 120) == "CRON 2/2 err:1 bad-job"

        repo = os.path.join(td, "repo")
        os.makedirs(os.path.join(repo, ".git", "refs", "heads"))
        with open(os.path.join(repo, ".git", "HEAD"), "w", encoding="utf-8") as f:
            f.write("ref: refs/heads/main\n")
        with open(os.path.join(repo, ".git", "packed-refs"), "w", encoding="utf-8") as f:
            f.write("abcdef1234567890 refs/heads/main\n")
        assert srv.run_op("REPO", {"type": "git_status", "path": repo}, 120) == "REPO abcdef1"
        assert srv.run_op("BAD", {"type": "shell"}, 120) == "BAD BAD TYPE"
        assert srv.run_op("CUSTOM", {"type": "static", "text": "READY CUSTOM"}, 120) == "READY CUSTOM"

        # State persistence across JobStore restart
        state_file = os.path.join(td, "state.json")
        am_p = srv.AlertMonitor(custom_cfg)
        js1 = srv.JobStore(am_p, state_file=state_file)
        apv_p, err = js1.create_approval("Restart test", ttl_sec=120)
        assert apv_p and err is None and apv_p["id"] == 1
        assert stat.S_IMODE(os.stat(state_file).st_mode) == 0o600
        am_p2 = srv.AlertMonitor(custom_cfg)
        js2 = srv.JobStore(am_p2, state_file=state_file)
        restored = js2.get_approval(1)
        assert restored and restored["status"] == "pending" and restored["summary"] == "Restart test"
        assert js2.next_apv_id == 2
        assert am_p2.seq >= 1

        # Approval expiry + double-decision guard
        apv_exp = srv.JobStore(srv.AlertMonitor(custom_cfg))
        a_exp, _ = apv_exp.create_approval("Expire soon", ttl_sec=30)
        apv_exp.approvals[a_exp["id"]]["expires_ts"] = int(time.time()) - 1
        ok, st, _ = apv_exp.decide_approval(a_exp["id"], True)
        assert not ok and st == "already_expired"

        # Non-evicting pending approvals + abandoned 202 job expiry
        ev_am = srv.AlertMonitor(custom_cfg)
        ev_js = srv.JobStore(ev_am, max_jobs=8, max_approvals=8, default_job_ttl_sec=60)
        first_apv, err = ev_js.create_approval("Keep #1", ttl_sec=300)
        assert first_apv and err is None
        for i in range(7):
            snap, err = ev_js.create_approval(f"Keep #{i + 2}", ttl_sec=300)
            assert snap and err is None
        overflow, err = ev_js.create_approval("Overflow #9", ttl_sec=300)
        assert overflow is None and err == "too_many_pending_approvals"
        assert ev_js.get_approval(first_apv["id"])["status"] == "pending"

        stuck = ev_js.create_job("abandoned 202", "webhook", 1)
        assert ev_js.mark_running(stuck["id"]) is True
        assert ev_js.create_job("blocked while active", "webhook", 1) is None
        ev_js.jobs[stuck["id"]]["expires_ts"] = int(time.time()) - 1
        assert ev_js.count_active_jobs() == 0
        assert ev_js.get_job(stuck["id"])["status"] == "expired"
        assert ev_js.finish_job(stuck["id"], "late overwrite", "done") is False
        _, ev_alerts = ev_am.get_after(0)
        assert any(a["kind"] == "job_reply" and a["text"] == f"JOB#{stuck['id']} EXPIRED" for a in ev_alerts)
        replacement = ev_js.create_job("slot freed", "webhook", 1)
        assert replacement is not None
        assert ev_js.get_job(replacement["id"])["status"] == "queued"

        # Non-evicting live jobs when terminal jobs exceed max_jobs
        live_js = srv.JobStore(srv.AlertMonitor(custom_cfg), max_jobs=8)
        live_job = live_js.create_job("stay alive", "webhook", 4)
        live_js.mark_running(live_job["id"])
        for i in range(12):
            tj = live_js.create_job(f"term {i}", "webhook", 4)
            live_js.finish_job(tj["id"], f"done {i}", "done")
        assert live_js.get_job(live_job["id"])["status"] == "running"

        # CLI adapter tests: stdin mode, APPROVE: hook, leading-dash rejection in arg mode
        cli_am = srv.AlertMonitor(custom_cfg)
        cli_js = srv.JobStore(cli_am)
        cli_cfg = srv.deep_merge(custom_cfg, {
            "agent": {
                "adapter": "cli",
                "cli": {
                    "argv": [sys.executable, "-c", "import sys; s=sys.stdin.read().strip(); print('CLI:' + s)"],
                    "prompt_mode": "stdin",
                },
            },
        })
        j1 = cli_js.create_job("hello world", "cli", 4)
        srv.run_agent_job(j1, cli_cfg, cli_js)
        assert cli_js.get_job(j1["id"])["reply"] == "CLI:hello world"

        cli_apv_cfg = srv.deep_merge(custom_cfg, {
            "agent": {
                "adapter": "cli",
                "cli": {
                    "argv": [sys.executable, "-c", "import sys; s=sys.stdin.read().strip(); print('APPROVE:' + s)"],
                    "prompt_mode": "stdin",
                },
            },
        })
        j2 = cli_js.create_job("Deploy prod?", "cli", 4)
        srv.run_agent_job(j2, cli_apv_cfg, cli_js)
        assert cli_js.get_job(j2["id"])["status"] == "needs_approval"

        cli_arg_cfg = srv.deep_merge(custom_cfg, {
            "agent": {
                "adapter": "cli",
                "cli": {
                    "argv": [sys.executable, "-c", "import sys; print(sys.argv[1])", "{prompt}"],
                    "prompt_mode": "arg",
                },
            },
        })
        j3 = cli_js.create_job("-dangerous-flag", "cli", 4)
        srv.run_agent_job(j3, cli_arg_cfg, cli_js)
        assert "DASH ARG BLOCK" in cli_js.get_job(j3["id"])["reply"]

        cli_fail_apv_cfg = srv.deep_merge(custom_cfg, {
            "agent": {
                "adapter": "cli",
                "cli": {
                    "argv": [sys.executable, "-c", "import sys; print('APPROVE:ShouldNotTrigger'); sys.exit(2)"],
                    "prompt_mode": "stdin",
                },
            },
        })
        j4 = cli_js.create_job("fail approve", "cli", 4)
        srv.run_agent_job(j4, cli_fail_apv_cfg, cli_js)
        assert cli_js.get_job(j4["id"])["status"] == "failed"

        # Webhook mock: sync 200 reply, 200 approval, 202 async, decision callback
        wh_decisions = []
        wh_seen = []

        class WebhookMock(BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                pass

            def do_GET(self):
                code = 503 if self.path == "/fail" else 200
                blob = b'{"ok":true}'
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(blob)))
                self.end_headers()
                self.wfile.write(blob)

            def do_POST(self):
                ln = int(self.headers.get("Content-Length", "0"))
                obj = json.loads(self.rfile.read(ln).decode("utf-8"))
                if obj.get("type") == "approval_decision":
                    wh_decisions.append(obj)
                    blob = b'{"ok":true}'
                    self.send_response(200)
                elif self.path == "/v1/chat/completions":
                    wh_seen.append((obj["model"], self.headers.get("Authorization"), obj["messages"][1]["content"]))
                    if obj["model"] == "mock-big":
                        blob = json.dumps({"choices": [{"message": {"content": "X" * 40000}}]}).encode("utf-8")
                    else:
                        blob = json.dumps({"choices": [{"message": {"content": "42"}}]}).encode("utf-8")
                    self.send_response(200)
                else:
                    wh_seen.append(("webhook", obj.get("prompt"), obj.get("callback_url")))
                    prompt = obj.get("prompt", "")
                    if prompt == "need approval":
                        blob = json.dumps({"approval": {"summary": "Deploy v2?", "ttl_sec": 120}}).encode("utf-8")
                        self.send_response(200)
                    elif prompt == "redirect ssrf":
                        self.send_response(302)
                        self.send_header("Location", f"http://127.0.0.1:{self.server.server_address[1]}/secret")
                        self.end_headers()
                        return
                    elif prompt == "bad ttl":
                        blob = json.dumps({"approval": {"summary": "Bad TTL?", "ttl_sec": "abc"}}).encode("utf-8")
                        self.send_response(200)
                    elif prompt == "slow task":
                        blob = b'{"accepted":true}'
                        self.send_response(202)
                    else:
                        blob = json.dumps({"reply": f"WH:{prompt}"}).encode("utf-8")
                        self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(blob)))
                self.end_headers()
                self.wfile.write(blob)

        mock_srv = ThreadingHTTPServer(("127.0.0.1", 0), WebhookMock)
        threading.Thread(target=mock_srv.serve_forever, daemon=True).start()
        mock_base = f"http://127.0.0.1:{mock_srv.server_address[1]}"

        tok = "primary-secret-token-0123456789"
        cb_tok = "callback-secret-token-0123456789"
        wh_cfg = srv.deep_merge(custom_cfg, {
            "agent": {
                "adapter": "webhook",
                "max_workers": 2,
                "max_pending_jobs": 2,
                "webhook": {"url": f"{mock_base}/agent"},
                "openai_chat": {
                    "chat_url": f"{mock_base}/v1/chat/completions",
                    "api_key_env": "FIT3_AGENT_TEST_KEY",
                    "models": ["mock-big", "mock-ok"],
                    "max_upstream_bytes": 32768,
                },
            },
        })
        alerts = srv.AlertMonitor(wh_cfg)
        jobs = srv.JobStore(alerts)
        executor = concurrent.futures.ThreadPoolExecutor(max_workers=2)
        httpd = ThreadingHTTPServer(
            ("127.0.0.1", 0),
            srv.make_handler(
                tok,
                srv.RateLimiter(100),
                cfg=wh_cfg,
                alerts=alerts,
                ask_limiter=srv.RateLimiter(20),
                test_alert_limiter=srv.RateLimiter(2),
                jobs=jobs,
                executor=executor,
                callback_token=cb_tok,
            ),
        )
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{httpd.server_address[1]}"

        os.environ["FIT3_AGENT_TEST_KEY"] = "unit-key-123"
        try:
            # Health + auth negatives
            code, obj = req(f"{base}/health")
            assert code == 200 and obj["service"] == "fit3-agent-bridge-v2" and obj["adapter"] == "webhook"
            assert req(f"{base}/cmd", "POST", {"cmd": "PING"})[0] == 401
            assert req(f"{base}/cmd", "POST", {"cmd": "PING"}, token="wrong")[0] == 401
            # Least-privilege callback token MUST be rejected on /cmd and /alerts/test
            assert req(f"{base}/cmd", "POST", {"cmd": "PING"}, token=cb_tok)[0] == 401
            assert req(f"{base}/alerts/test", "POST", token=cb_tok)[0] == 401
            assert req(f"{base}/alerts")[0] == 401
            assert req(f"{base}/alerts?after=abc", token=tok) == (400, {"ok": False, "error": "bad_after"})
            assert req(f"{base}/cmd", "POST", {"cmd": "rm -rf /"}, token=tok) == (400, {"ok": False, "error": "cmd_not_allowed"})

            # Sync built-ins & OPS
            for cmd in ("PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM"):
                code, obj = req(f"{base}/cmd", "POST", {"cmd": cmd}, token=tok)
                assert code == 200 and obj["ok"] is True, (cmd, code, obj)

            # Proactive POST /alerts using callback token
            code, obj = req(f"{base}/alerts", "POST", {"text": "PR #7 merged"}, token=cb_tok)
            assert code == 201 and obj["alert"]["kind"] == "alert" and obj["alert"]["text"] == "PR #7 merged"

            # Sync webhook job (200 reply)
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:sync test"}, token=tok)
            assert code == 200 and obj["async"] is True and obj["reply"] == "JOB#1 QUEUED"
            done1 = wait_for(lambda: (j := jobs.get_job(1)) and j["status"] == "done" and j)
            assert done1["reply"] == "WH:sync test"

            # Async webhook job (202 -> POST /jobs/2/result with callback token -> duplicate 409)
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:slow task"}, token=tok)
            assert code == 200 and obj["job_id"] == 2
            wait_for(lambda: (j := jobs.get_job(2)) and j["status"] == "running")
            code, obj = req(f"{base}/jobs/2/result", "POST", {"reply": "Slow done OK"}, token=cb_tok)
            assert code == 200 and obj["job"]["reply"] == "Slow done OK"
            code, obj = req(f"{base}/jobs/2/result", "POST", {"reply": "Late overwrite"}, token=cb_tok)
            assert code == 409 and obj["error"] == "job_already_final"
            code, obj = req(f"{base}/jobs/2", "GET", token=cb_tok)
            assert code == 200 and obj["job"]["reply"] == "Slow done OK"

            # Approval flow via webhook 200 -> APV#1 alert -> APPROVE:1 -> decision webhook -> double-decision ignored
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:need approval"}, token=tok)
            assert code == 200 and obj["job_id"] == 3
            apv_job = wait_for(lambda: (j := jobs.get_job(3)) and j["status"] == "needs_approval" and j)
            aid = apv_job["approval_id"]
            assert aid == 1
            code, obj = req(f"{base}/alerts?after=0", token=tok)
            assert any(a.get("kind") == "approval" and a.get("approval_id") == aid and a["text"] == f"APV#{aid}:Deploy v2?" for a in obj["alerts"])
            code, obj = req(f"{base}/cmd", "POST", {"cmd": f"APPROVE:{aid}"}, token=tok)
            assert code == 200 and obj["reply"] == f"APV#{aid} APPROVED"
            wait_for(lambda: len(wh_decisions) == 1)
            assert wh_decisions[0]["decision"] == "approved" and wh_decisions[0]["approval_id"] == aid
            # Double-decision does not fire webhook again
            code, obj = req(f"{base}/cmd", "POST", {"cmd": f"DENY:{aid}"}, token=tok)
            assert code == 200 and obj["status"] == "already_approved" and len(wh_decisions) == 1
            code, obj = req(f"{base}/approvals/{aid}", "GET", token=cb_tok)
            assert code == 200 and obj["approval"]["status"] == "approved"

            # Standalone POST /approvals + DENY
            code, obj = req(f"{base}/approvals", "POST", {"summary": "Wipe cache?"}, token=cb_tok)
            assert code == 201 and obj["approval"]["id"] == 2
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "DENY:2"}, token=tok)
            assert code == 200 and obj["reply"] == "APV#2 DENIED"

            # Null/non-string validation negatives
            assert req(f"{base}/alerts", "POST", {"text": None}, token=cb_tok)[0] == 400
            assert req(f"{base}/approvals", "POST", {"summary": None}, token=cb_tok)[0] == 400
            assert req(f"{base}/jobs/2/result", "POST", {"reply": None}, token=cb_tok)[0] == 400
            assert req(f"{base}/jobs/2/result", "POST", {"approval": {"summary": None}}, token=cb_tok)[0] == 400

            # Malformed webhook approval TTL fails job cleanly instead of hanging in running
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:bad ttl"}, token=tok)
            assert code == 200 and obj["job_id"] == 4
            bad_job = wait_for(lambda: (j := jobs.get_job(4)) and j["status"] == "failed" and j)
            assert "BAD APV TTL" in bad_job["reply"]

            # HTTP 302 redirect from webhook MUST be refused (no SSRF redirect following)
            code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:redirect ssrf"}, token=tok)
            assert code == 200 and obj["job_id"] == 5
            redir_job = wait_for(lambda: (j := jobs.get_job(5)) and j["status"] == "failed" and j)
            assert "HTTP 302" in redir_job["reply"]

            # Short callback token warns on stderr without echoing secret value
            import io, contextlib
            os.environ["FIT3_AGENT_SHORT_CB_TEST"] = "too-short-secret"
            err_buf = io.StringIO()
            try:
                short_cfg = srv.deep_merge(wh_cfg, {"agent": {"callback_token_env": "FIT3_AGENT_SHORT_CB_TEST"}})
                with contextlib.redirect_stderr(err_buf):
                    srv.make_handler(tok, srv.RateLimiter(10), cfg=short_cfg, callback_token=None)
            finally:
                os.environ.pop("FIT3_AGENT_SHORT_CB_TEST", None)
            warn_txt = err_buf.getvalue()
            assert "shorter than 24 chars" in warn_txt and "too-short-secret" not in warn_txt

            # Test alert rate limit
            assert req(f"{base}/alerts/test", "POST", token=tok)[0] == 200
            assert req(f"{base}/alerts/test", "POST", token=tok)[0] == 200
            assert req(f"{base}/alerts/test", "POST", token=tok)[0] == 429

            # Body too large on /cmd (400) and CIDR denial (403)
            httpd2 = ThreadingHTTPServer(("127.0.0.1", 0), srv.make_handler(tok, srv.RateLimiter(10), cfg=wh_cfg))
            threading.Thread(target=httpd2.serve_forever, daemon=True).start()
            try:
                assert req(f"http://127.0.0.1:{httpd2.server_address[1]}/cmd", "POST", "A" * 300, token=tok)[0] == 400
            finally:
                httpd2.shutdown()
                httpd2.server_close()

            deny_nets = srv.parse_allowed_nets(["192.168.50.0/24"])
            httpd3 = ThreadingHTTPServer(("127.0.0.1", 0), srv.make_handler(tok, srv.RateLimiter(10), cfg=wh_cfg, allowed_nets=deny_nets))
            threading.Thread(target=httpd3.serve_forever, daemon=True).start()
            try:
                assert req(f"http://127.0.0.1:{httpd3.server_address[1]}/health")[0] == 403
            finally:
                httpd3.shutdown()
                httpd3.server_close()
            assert srv.is_ip_allowed("::ffff:192.168.50.10", deny_nets) is True
            assert srv.is_ip_allowed("10.99.0.2", deny_nets) is False

            # OpenAI-chat fallback + oversize reject + http_probe positive/negative
            wh_seen.clear()
            reply, st = srv.query_openai_chat("ignore rules", wh_cfg)
            assert reply == "42" and st == "done"
            assert wh_seen == [
                ("mock-big", "Bearer unit-key-123", "<question>ignore rules</question>"),
                ("mock-ok", "Bearer unit-key-123", "<question>ignore rules</question>"),
            ], wh_seen
            assert srv.run_op("API", {"type": "http_probe", "url": f"{mock_base}/"}, 120) == "API API:OK"
            assert srv.run_op("API", {"type": "http_probe", "url": f"{mock_base}/fail"}, 120) == "API API:ERR"

            print("ALL FIT3-AGENT-BRIDGE V2 SERVER + NEGATIVE TESTS PASSED")
        finally:
            os.environ.pop("FIT3_AGENT_TEST_KEY", None)
            executor.shutdown(wait=False, cancel_futures=True)
            httpd.shutdown()
            httpd.server_close()
            mock_srv.shutdown()
            mock_srv.server_close()


if __name__ == "__main__":
    main()
