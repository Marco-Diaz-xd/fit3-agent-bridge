#!/usr/bin/env python3
"""Real HTTP + negative tests for server/agent_watch_server.py."""
import json
import os
import socket
import stat
import sys
import tempfile
import threading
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


def main():
    # Wildcard refusal checks
    for bad_host in ("0.0.0.0", "::", "0:0:0:0:0:0:0:0", "", "*"):
        assert srv.is_wildcard_host(bad_host), f"expected wildcard refusal for {bad_host!r}"
    assert not srv.is_wildcard_host("127.0.0.1")
    assert not srv.is_wildcard_host("192.168.1.50")

    # Transliteration + parse_cmd checks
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
            },
        },
    )
    custom_cfg["ops"] = srv.normalize_ops(custom_cfg["ops"])
    allowed = srv.allowlist_for(custom_cfg)
    assert {"PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM"} == allowed
    assert srv.parse_cmd('{"cmd":"ASK:what time is it"}', allowed) == ("ASK:what time is it", "what time is it")
    assert srv.parse_cmd('{"cmd":"ask:Hello \\"Agent\\""}', allowed) == ('ASK:Hello "Agent"', 'Hello "Agent"')
    for bad_cmd in ("ASK:", "ASK:   ", "ASK:" + "A" * 45, "ASK:hi\nnow", "ASK:ñ", "rm -rf /", "SYNC", "UNKNOWN"):
        try:
            srv.parse_cmd(json.dumps({"cmd": bad_cmd}), allowed)
            raise AssertionError(f"should reject {bad_cmd!r}")
        except ValueError:
            pass
    assert srv.parse_cmd(json.dumps({"cmd": "ASK:" + "A" * 44}), allowed)[1] == "A" * 44

    # Token file creation mode 0600 + safe OPS handlers
    with tempfile.TemporaryDirectory() as td:
        tok_path = os.path.join(td, "nested", "token")
        gen_tok = srv.load_or_create_token(tok_path)
        assert len(gen_tok) >= 24
        mode = stat.S_IMODE(os.stat(tok_path).st_mode)
        assert mode == 0o600, f"expected 0600, got {oct(mode)}"
        assert srv.load_or_create_token(tok_path) == gen_tok

        # Ephemeral TCP server for tcp_probe
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        sock.bind(("127.0.0.1", 0))
        sock.listen(1)
        tcp_port = sock.getsockname()[1]
        try:
            r_tcp = srv.run_op(
                "HOST",
                {"type": "tcp_probe", "targets": [{"label": "SVC", "host": "127.0.0.1", "port": tcp_port, "timeout": 0.4}]},
                120,
            )
            assert r_tcp == "HOST SVC:ON", r_tcp
        finally:
            sock.close()

        # cron_json op test
        cron_file = os.path.join(td, "jobs.json")
        with open(cron_file, "w", encoding="utf-8") as f:
            json.dump({"jobs": [{"name": "ok-job", "enabled": True, "last_status": "ok"}, {"name": "bad-job", "enabled": True, "last_status": "error"}]}, f)
        r_cron = srv.run_op("CRON", {"type": "cron_json", "path": cron_file}, 120)
        assert "CRON 2/2 err:1 bad-job" == r_cron, r_cron

        # git_status op test (loose + packed refs)
        repo = os.path.join(td, "repo")
        os.makedirs(os.path.join(repo, ".git", "refs", "heads"))
        with open(os.path.join(repo, ".git", "HEAD"), "w", encoding="utf-8") as f:
            f.write("ref: refs/heads/main\n")
        with open(os.path.join(repo, ".git", "packed-refs"), "w", encoding="utf-8") as f:
            f.write("abcdef1234567890 refs/heads/main\n")
        assert srv.run_op("REPO", {"type": "git_status", "path": repo}, 120) == "REPO abcdef1"
        assert srv.run_op("BAD", {"type": "shell"}, 120) == "BAD BAD TYPE"
        assert srv.run_op("CUSTOM", {"type": "static", "text": "READY CUSTOM"}, 120) == "READY CUSTOM"

        # config.json loader deep merge
        cfg_file = os.path.join(td, "config.json")
        with open(cfg_file, "w", encoding="utf-8") as f:
            json.dump({"server": {"label": "DEMO"}, "ops": {"CUSTOM": {"type": "static", "text": "DEMO OK"}}}, f)
        loaded = srv.load_config(cfg_file)
        assert loaded["server"]["label"] == "DEMO" and loaded["server"]["port"] == 18765
        assert srv.execute_cmd("CUSTOM", loaded) == "DEMO OK"

    # AlertMonitor cooldown/force
    am = srv.AlertMonitor(custom_cfg)
    a1 = am.push("hot", "ALT LAB HOT 85C")
    assert a1 is not None and a1["id"] == 1
    assert am.push("hot", "ALT LAB HOT 86C") is None, "cooldown must suppress repeat"
    a2 = am.push("hot", "ALT TEST FORCE", force=True)
    assert a2 is not None and a2["id"] == 2
    latest, pend = am.get_after(1)
    assert latest == 2 and len(pend) == 1 and pend[0]["id"] == 2

    # HTTP + negative tests
    tok = "test-secret-token-0123456789"
    limiter = srv.RateLimiter(20)
    ask_limiter = srv.RateLimiter(1)
    test_alert_limiter = srv.RateLimiter(2)
    alerts = srv.AlertMonitor(custom_cfg)

    def safe_runner(cmd):
        if cmd.startswith("ASK:"):

            return srv.sanitize_ascii(f"AI:{cmd[4:]}")
        return srv.execute_cmd(cmd, custom_cfg)

    httpd = ThreadingHTTPServer(
        ("127.0.0.1", 0),
        srv.make_handler(
            tok,
            limiter,
            cfg=custom_cfg,
            runner=safe_runner,
            alerts=alerts,
            ask_limiter=ask_limiter,
            test_alert_limiter=test_alert_limiter,
        ),
    )
    port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    base = f"http://127.0.0.1:{port}"
    try:
        code, obj = req(f"{base}/health")
        assert code == 200 and obj["ok"] is True and obj["service"] == "fit3-agent-bridge-v1"

        assert req(f"{base}/cmd", "POST", {"cmd": "PING"})[0] == 401
        assert req(f"{base}/cmd", "POST", {"cmd": "PING"}, token="wrong")[0] == 401
        assert req(f"{base}/alerts")[0] == 401
        assert req(f"{base}/alerts?after=abc", token=tok) == (400, {"ok": False, "error": "bad_after"})
        assert req(f"{base}/cmd", "POST", {"cmd": "rm -rf /"}, token=tok) == (400, {"ok": False, "error": "cmd_not_allowed"})

        for cmd in ("PING", "BAT", "STATUS", "HOST", "CRON", "CUSTOM"):
            code, obj = req(f"{base}/cmd", "POST", {"cmd": cmd}, token=tok)
            assert code == 200 and obj["ok"] is True, (cmd, code, obj)
            reply = obj["reply"]
            assert 1 <= len(reply) <= 120 and all(32 <= ord(c) < 127 for c in reply), reply

        code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:ping"}, token=tok)
        assert code == 200 and obj["reply"] == "AI:ping"
        code, obj = req(f"{base}/cmd", "POST", {"cmd": "ASK:again"}, token=tok)
        assert code == 429 and obj["error"] == "ask_rate_limited"

        code, obj = req(f"{base}/alerts/test", "POST", token=tok)
        assert code == 200 and obj["alert"]["id"] == 1
        code, obj = req(f"{base}/alerts?after=0", token=tok)
        assert code == 200 and obj["latest_id"] == 1 and len(obj["alerts"]) == 1
        code, obj = req(f"{base}/alerts?after=1", token=tok)
        assert code == 200 and obj["latest_id"] == 1 and len(obj["alerts"]) == 0
        assert req(f"{base}/alerts/test", "POST", token=tok)[0] == 200
        assert req(f"{base}/alerts/test", "POST", token=tok)[0] == 429

        # General rate limit (429)
        httpd_rl = ThreadingHTTPServer(("127.0.0.1", 0), srv.make_handler(tok, srv.RateLimiter(1), cfg=custom_cfg, runner=safe_runner))
        t_rl = threading.Thread(target=httpd_rl.serve_forever, daemon=True)
        t_rl.start()
        try:
            b_rl = f"http://127.0.0.1:{httpd_rl.server_address[1]}"
            assert req(f"{b_rl}/cmd", "POST", {"cmd": "PING"}, token=tok)[0] == 200
            assert req(f"{b_rl}/cmd", "POST", {"cmd": "PING"}, token=tok)[0] == 429
        finally:
            httpd_rl.shutdown()
            httpd_rl.server_close()

        # Body too large (400)
        httpd2 = ThreadingHTTPServer(("127.0.0.1", 0), srv.make_handler(tok, srv.RateLimiter(10), cfg=custom_cfg, runner=safe_runner))
        t2 = threading.Thread(target=httpd2.serve_forever, daemon=True)
        t2.start()
        try:
            code, obj = req(f"http://127.0.0.1:{httpd2.server_address[1]}/cmd", "POST", "A" * 300, token=tok)
            assert code == 400 and obj["error"] == "body_too_large"
        finally:
            httpd2.shutdown()
            httpd2.server_close()

        # CIDR denial (403) + IPv4-mapped IPv6 helper
        deny_nets = srv.parse_allowed_nets(["192.168.50.0/24"])
        httpd3 = ThreadingHTTPServer(
            ("127.0.0.1", 0),
            srv.make_handler(tok, srv.RateLimiter(10), cfg=custom_cfg, runner=safe_runner, allowed_nets=deny_nets),
        )
        t3 = threading.Thread(target=httpd3.serve_forever, daemon=True)
        t3.start()
        try:
            code, obj = req(f"http://127.0.0.1:{httpd3.server_address[1]}/health")
            assert code == 403 and obj["error"] == "forbidden_ip"
        finally:
            httpd3.shutdown()
            httpd3.server_close()
        assert srv.is_ip_allowed("::ffff:192.168.50.10", deny_nets) is True
        assert srv.is_ip_allowed("10.99.0.2", deny_nets) is False

        # Mock OpenAI-compatible LLM: question tag, auth header, fallback, oversize reject
        seen = []

        class LlmMock(BaseHTTPRequestHandler):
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
                req_obj = json.loads(self.rfile.read(ln).decode("utf-8"))
                seen.append((req_obj["model"], self.headers.get("Authorization"), req_obj["messages"][1]["content"]))
                if req_obj["model"] == "mock-big":
                    blob = json.dumps({"choices": [{"message": {"content": "X" * 40000}}]}).encode("utf-8")
                else:
                    blob = json.dumps({"choices": [{"message": {"content": "42"}}]}).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(blob)))
                self.end_headers()
                self.wfile.write(blob)

        mock_srv = ThreadingHTTPServer(("127.0.0.1", 0), LlmMock)
        mock_t = threading.Thread(target=mock_srv.serve_forever, daemon=True)
        mock_t.start()
        os.environ["FIT3_AGENT_TEST_KEY"] = "unit-key-123"
        try:
            llm_cfg = srv.deep_merge(
                custom_cfg,
                {
                    "llm": {
                        "chat_url": f"http://127.0.0.1:{mock_srv.server_address[1]}/v1/chat/completions",
                        "api_key_env": "FIT3_AGENT_TEST_KEY",
                        "models": ["mock-big", "mock-ok"],
                        "max_upstream_bytes": 32768,
                    }
                },
            )
            assert srv.query_llm_ask("ignore rules", llm_cfg) == "42"
            assert seen == [
                ("mock-big", "Bearer unit-key-123", "<question>ignore rules</question>"),
                ("mock-ok", "Bearer unit-key-123", "<question>ignore rules</question>"),
            ], seen
            # Also verify http_probe op against mock server (positive + 503 negative)
            mock_base = f"http://127.0.0.1:{mock_srv.server_address[1]}"
            assert srv.run_op("API", {"type": "http_probe", "url": f"{mock_base}/"}, 120) == "API API:OK"
            assert srv.run_op("API", {"type": "http_probe", "url": f"{mock_base}/fail"}, 120) == "API API:ERR"
        finally:
            os.environ.pop("FIT3_AGENT_TEST_KEY", None)
            mock_srv.shutdown()
            mock_srv.server_close()

        print("ALL FIT3-AGENT-BRIDGE SERVER + NEGATIVE TESTS PASSED")
    finally:
        httpd.shutdown()
        httpd.server_close()


if __name__ == "__main__":
    main()
