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

    def test_console_html_requires_admin_session(self):
        def page(path, **headers):
            with urlopen(Request(self.url + path, headers=headers), timeout=8) as response:
                self.assertEqual(response.headers["Cache-Control"], "no-store")
                self.assertEqual(response.headers["X-Frame-Options"], "DENY")
                return response.read().decode(), response.headers

        self.assertIn('id="login"', page("/")[0])
        Accounts(self.root).provision_admin("admin", self.admin_password)
        Accounts(self.root).create("reader", self.viewer_password, "viewer")
        app.PROJECT_REGISTRY["server_admin_token"] = "local-test-token"
        viewer = self.login("reader", self.viewer_password)
        for path in ("/", "/index.html", "/web", "/web/", "/web/index.html"):
            for headers in ({}, {"Cookie": viewer}, {"Authorization": "Bearer local-test-token"}):
                html, response_headers = page(path, **headers)
                self.assertIn('id="login"', html)
                self.assertNotIn('id="accountTopButton"', html)
                self.assertIn("frame-ancestors 'none'", response_headers["Content-Security-Policy"])

        login = "/api/auth/admin-login"
        self.error(401, login, body={"username": "reader", "password": self.viewer_password})
        self.error(403, login, body={"username": "admin", "password": self.admin_password},
                   headers={"Origin": "https://other.example"})
        host = self.url.split("://")[1]
        _, response_headers = self.request(login, body={"username": "admin", "password": self.admin_password},
                                           headers={"Origin": "https://" + host})
        session = SimpleCookie(response_headers["Set-Cookie"])["cu_session"]
        self.assertTrue(session["secure"])
        cookie = "cu_session=" + session.value
        html, _ = page("/web/index.html", Cookie=cookie)
        self.assertIn('id="accountTopButton"', html)
        self.assertNotIn('id="login"', html)
        self.assertIn('id="setLauncherTitle"', html)
        self.assertIn('id="announcementForm"', html)
        launcher_title = "/api/launcher/title"
        title = {"gameTitle": "避难所"}
        for unauthorized in ("", viewer):
            self.error(401, launcher_title, body=title, cookie=unauthorized)
        self.request(launcher_title, body=title, cookie=cookie)
        self.assertEqual(self.request("/api/launcher/runtime")[0]["gameTitle"], title["gameTitle"])
        self.request("/api/auth/logout", method="POST", cookie=cookie)
        self.assertIn('id="login"', page("/", Cookie=cookie)[0])

    def test_announcement_draft_publish_edit_and_unpublish(self):
        public = "/api/announcements"
        manage = public + "/manage"
        draft = {"title": "维护通知", "body": "今晚维护\n请提前退出。", "published": False, "revision": 0}
        self.assertIsNone(self.request(public)[0]["announcement"])
        self.error(401, manage, body=draft)
        accounts = Accounts(self.root)
        accounts.provision_admin("admin", self.admin_password)
        accounts.create("reader", self.viewer_password, "viewer")
        reader = self.login("reader", self.viewer_password)
        self.error(403, manage, cookie=reader)
        self.error(403, manage, body=draft, cookie=reader)
        admin = self.login("admin", self.admin_password)
        self.error(403, manage, body=draft, cookie=admin, headers={"Origin": "https://other.example"})
        self.error(400, manage, body={**draft, "body": "", "published": True}, cookie=admin)
        self.error(400, manage, body={**draft, "title": "字" * 121}, cookie=admin)
        saved = self.request(manage, body=draft, cookie=admin)[0]["announcement"]
        self.assertEqual(saved["revision"], 1)
        self.assertEqual(self.request(manage, cookie=admin)[0]["announcement"], saved)
        self.assertIsNone(self.request(public)[0]["announcement"])
        second = self.root / "second"
        second.mkdir()
        (second / "config.json").write_text(json.dumps({"project": "Second", "workspace_dir": "workspace"}),
                                            encoding="utf-8")
        app.PROJECT_REGISTRY["projects"]["second"] = {"config": "second/config.json"}
        published = self.request(manage, body={**saved, "published": True}, cookie=admin)[0]["announcement"]
        visible, headers = self.request(public)
        self.assertEqual(headers["Cache-Control"], "no-store")
        self.assertEqual(visible["announcement"], {key: published[key] for key in ("title", "body", "updatedAt")})
        self.assertIsNone(self.request("/second" + public)[0]["announcement"])
        self.error(409, manage, body=draft, cookie=admin)
        edited = self.request(manage, body={**published, "body": "维护延期"}, cookie=admin)[0]["announcement"]
        self.assertEqual(self.request(public)[0]["announcement"]["body"], "维护延期")
        self.request(manage, body={**edited, "published": False}, cookie=admin)
        self.assertIsNone(self.request(public)[0]["announcement"])
        self.assertEqual(self.request(manage, cookie=admin)[0]["announcement"]["body"], "维护延期")
