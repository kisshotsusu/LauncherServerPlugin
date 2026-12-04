import json
from http.cookies import SimpleCookie
from http.server import ThreadingHTTPServer
from pathlib import Path
import tempfile
import threading
import unittest
from urllib.error import HTTPError
from urllib.request import Request, urlopen

from accounts import Accounts
from config import load_config
import run_server as app


class AccountHTTPTests(unittest.TestCase):
    admin_password = "example admin passphrase"
    viewer_password = "example viewer passphrase"

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        config_path = self.root / "config.json"
        config_path.write_text(json.dumps({"project": "Test", "workspace_dir": "workspace"}), encoding="utf-8")
        app.UpdateHandler.cfg = load_config(str(config_path))
        app.init_projects(str(config_path))
        self.addCleanup(app._PROJECT_CFG_CACHE.clear)
        self.addCleanup(app._CFG_MTIME_CACHE.clear)

        class QuietHandler(app.UpdateHandler):
            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(("127.0.0.1", 0), QuietHandler)
        self.url = f"http://127.0.0.1:{server.server_port}"
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)

    def request(self, path, *, body=None, method=None, cookie="", headers=None):
        request_headers = {**(headers or {})}
        if body is not None:
            request_headers["Content-Type"] = "application/json"
        if cookie:
            request_headers["Cookie"] = cookie
        request = Request(self.url + path, data=json.dumps(body).encode() if body is not None else None,
                          method=method, headers=request_headers)
        with urlopen(request, timeout=8) as response:
            return json.load(response), response.headers

    def error(self, expected, path, **kwargs):
        with self.assertRaises(HTTPError) as caught:
            self.request(path, **kwargs)
        with caught.exception as response:
            self.assertEqual(response.code, expected)
            self.assertIn("error", json.load(response))

    def login(self, username, password):
        _, headers = self.request("/api/auth/login", body={"username": username, "password": password})
        cookie = SimpleCookie(headers["Set-Cookie"])
        self.assertTrue(cookie["cu_session"]["httponly"])
        self.assertEqual(cookie["cu_session"]["samesite"], "Strict")
        return "cu_session=" + cookie["cu_session"].value

    def test_bootstrap_preserves_client_delivery_and_locks_management(self):
        self.assertFalse(self.request("/api/auth/session")[0]["enabled"])
        self.assertTrue(self.request("/api/config")[0]["ok"])
        self.error(409, "/api/accounts")
        Accounts(self.root).provision_admin("Admin", self.admin_password)
        self.assertTrue(self.request("/api/auth/session")[0]["enabled"])
        self.assertNotIn("configPath", self.request("/api/status")[0])
        self.assertIn("versions", self.request("/api/versions")[0])
        for path in ("/api/config", "/api/projects", "/api/workspace", "/api/versions?all=1"):
            self.error(401, path)
        self.error(401, "/api/projects", body={"key": "blocked"})
        self.error(401, "/api/enabled_versions", body={"versions": []})
        self.error(401, "/api/auth/login", body={"username": "admin", "password": "wrong"})

        cookie = self.login("ADMIN", self.admin_password)
        self.assertEqual(self.request("/api/auth/session", cookie=cookie)[0]["account"]["username"], "admin")
        self.assertEqual(self.request("/api/accounts", cookie=cookie)[0]["accounts"],
                         [{"username": "admin", "role": "admin", "enabled": True}])
        self.assertNotIn(self.admin_password.encode(), Accounts(self.root).path.read_bytes())
        self.error(403, "/api/accounts", body={"username": "wrong"}, cookie=cookie, headers={"Origin": "https://other.example"})
        self.error(400, "/api/accounts/admin", body={"enabled": False}, cookie=cookie)
        self.error(400, "/api/accounts/admin", method="DELETE", cookie=cookie)

    def test_viewer_role_password_changes_disable_and_logout(self):
        Accounts(self.root).provision_admin("admin", self.admin_password)
        admin = self.login("admin", self.admin_password)
        profile = {"username": "reader", "password": self.viewer_password, "role": "viewer"}
        self.request("/api/accounts", body=profile, cookie=admin)
        self.error(400, "/api/accounts", body=profile, cookie=admin)
        reader = self.login("reader", self.viewer_password)
        self.assertTrue(self.request("/api/config", cookie=reader)[0]["ok"])
        self.error(403, "/api/accounts", cookie=reader)
        self.error(401, "/api/config/update", body={}, cookie=reader)
        self.error(403, "/api/versions?rebuild=1", cookie=reader)

        replacement = self.viewer_password + " rotated"
        self.request("/api/accounts/reader", body={"password": replacement}, cookie=admin)
        self.error(401, "/api/config", cookie=reader)
        self.error(401, "/api/auth/login", body={"username": "reader", "password": self.viewer_password})
        reader = self.login("reader", replacement)
        self.request("/api/accounts/reader", body={"enabled": False}, cookie=admin)
        self.error(401, "/api/config", cookie=reader)
        self.error(401, "/api/auth/login", body={"username": "reader", "password": replacement})
        self.request("/api/accounts/reader", method="DELETE", cookie=admin)
        _, headers = self.request("/api/auth/logout", method="POST", cookie=admin)
        self.assertIn("Max-Age=0", headers["Set-Cookie"])
        self.error(401, "/api/accounts", cookie=admin)

    def test_explicit_legacy_api_token_remains_valid(self):
        Accounts(self.root).provision_admin("admin", self.admin_password)
        app.PROJECT_REGISTRY["server_admin_token"] = "local-test-token"
        headers = {"Authorization": "Bearer local-test-token"}
        result, _ = self.request("/api/enabled_versions", body={"versions": []}, headers=headers)
        self.assertTrue(result["ok"])
        self.error(401, "/api/accounts", headers=headers)
