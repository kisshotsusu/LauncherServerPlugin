"""Server-wide console accounts and opaque sessions."""
from collections import OrderedDict
from contextlib import contextmanager
import hashlib
import hmac
import os
from pathlib import Path
import re
import secrets
import sqlite3
import threading
import time

SESSION_AGE = 12 * 60 * 60
COOKIE = "cu_session"
ROLES = ("admin", "viewer")
ITERATIONS = 600_000
USERNAME = re.compile(r"[a-z0-9][a-z0-9_.-]{2,31}")
TOKEN = re.compile(r"[A-Za-z0-9_-]{43}")

SCHEMA = """
CREATE TABLE IF NOT EXISTS accounts (
  username TEXT PRIMARY KEY,
  role TEXT NOT NULL CHECK (role IN ('admin', 'viewer')),
  enabled INTEGER NOT NULL CHECK (enabled IN (0, 1)),
  salt BLOB NOT NULL,
  password_hash BLOB NOT NULL
);
CREATE TABLE IF NOT EXISTS sessions (
  token_hash BLOB PRIMARY KEY,
  username TEXT NOT NULL REFERENCES accounts(username) ON DELETE CASCADE,
  expires INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS sessions_username ON sessions(username);
"""


def normalize_username(value):
    name = value.strip().lower() if isinstance(value, str) else ""
    if not USERNAME.fullmatch(name):
        raise ValueError("账户名须为 3–32 个英文字母、数字或 ._-，首位为字母或数字")
    return name


def password_hash(password, salt):
    return hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt, ITERATIONS)


def new_password(password):
    if not isinstance(password, str) or not 12 <= len(password) <= 256:
        raise ValueError("密码长度须为 12–256 个字符")
    salt = secrets.token_bytes(16)
    return salt, password_hash(password, salt)


def token_hash(token):
    return hashlib.sha256(token.encode("ascii")).digest() if TOKEN.fullmatch(token or "") else None


def public(row):
    return {"username": row["username"], "role": row["role"], "enabled": bool(row["enabled"])}


class Accounts:
    def __init__(self, directory):
        self.path = Path(directory) / ".cloud-update-accounts.sqlite3"
        self.attempts = OrderedDict()
        self.lock = threading.Lock()

    @property
    def enabled(self):
        return self.path.exists()

    @contextmanager
    def connect(self, write=False):
        db = sqlite3.connect(self.path.resolve().as_uri() + "?mode=rw", uri=True)
        try:
            db.row_factory = sqlite3.Row
            db.execute("PRAGMA foreign_keys = ON")
            if write:
                db.execute("BEGIN IMMEDIATE")
            with db:
                yield db
        finally:
            db.close()

    def provision_admin(self, username, password):
        name = normalize_username(username)
        salt, digest = new_password(password)
        fd = os.open(self.path, os.O_CREAT | os.O_WRONLY, 0o600)
        os.close(fd)
        with self.connect() as db:
            db.executescript(SCHEMA)
            self._insert(db, name, "admin", salt, digest)

    def _insert(self, db, name, role, salt, digest):
        if role not in ROLES:
            raise ValueError("无效的账户角色")
        try:
            db.execute("INSERT INTO accounts VALUES (?, ?, 1, ?, ?)", (name, role, salt, digest))
        except sqlite3.IntegrityError as exc:
            raise ValueError("账户名已存在") from exc
        return {"username": name, "role": role, "enabled": True}

    def list(self):
        with self.connect() as db:
            return [public(row) for row in db.execute("SELECT username, role, enabled FROM accounts ORDER BY username")]

    def create(self, username, password, role):
        name = normalize_username(username)
        salt, digest = new_password(password)
        with self.connect(write=True) as db:
            return self._insert(db, name, role, salt, digest)

    def update(self, username, changes, *, remove=False):
        name = normalize_username(username)
        replacement = new_password(changes["password"]) if "password" in changes else None
        with self.connect(write=True) as db:
            row = db.execute("SELECT * FROM accounts WHERE username = ?", (name,)).fetchone()
            if row is None:
                raise LookupError("账户不存在")
            role, enabled = changes.get("role", row["role"]), changes.get("enabled", bool(row["enabled"]))
            if role not in ROLES or not isinstance(enabled, bool):
                raise ValueError("账户角色或状态无效")
            if row["role"] == "admin" and row["enabled"] and (remove or role != "admin" or not enabled):
                other = db.execute("SELECT 1 FROM accounts WHERE role = 'admin' AND enabled = 1 AND username != ?", (name,)).fetchone()
                if other is None:
                    raise ValueError("必须保留至少一个启用的管理员账户")
            if remove:
                db.execute("DELETE FROM accounts WHERE username = ?", (name,))
                return None
            salt, digest = replacement or (row["salt"], row["password_hash"])
            if replacement or role != row["role"] or enabled != bool(row["enabled"]):
                db.execute("UPDATE accounts SET role = ?, enabled = ?, salt = ?, password_hash = ? WHERE username = ?",
                           (role, enabled, salt, digest, name))
                db.execute("DELETE FROM sessions WHERE username = ?", (name,))
            return {"username": name, "role": role, "enabled": enabled}

    def allow_login(self, address):
        now = time.monotonic()
        with self.lock:
            start, count = self.attempts.pop(address, (now, 0))
            if now - start >= 60:
                start, count = now, 0
            self.attempts[address] = (start, min(count + 1, 11))
            if len(self.attempts) > 2048:
                self.attempts.popitem(last=False)
            return count < 10

    def login(self, username, password, *, admin_only=False):
        try:
            name = normalize_username(username)
        except ValueError:
            name = ""
        if not isinstance(password, str) or not 1 <= len(password) <= 256:
            return None
        with self.connect() as db:
            row = db.execute("SELECT * FROM accounts WHERE username = ?", (name,)).fetchone()
        digest = password_hash(password, row["salt"] if row else bytes(16))
        if row is None or not hmac.compare_digest(digest, row["password_hash"]) or not row["enabled"]:
            return None
        session = secrets.token_urlsafe(32)
        expires = int(time.time())
        with self.connect(write=True) as db:
            # 计算密码散列期间可能有管理员重置、停用或删除该账户。
            current = db.execute("SELECT * FROM accounts WHERE username = ?", (name,)).fetchone()
            if current is None or not current["enabled"] or current["password_hash"] != row["password_hash"]:
                return None
            if admin_only and current["role"] != "admin":
                return None
            db.execute("DELETE FROM sessions WHERE expires <= ?", (expires,))
            db.execute("INSERT INTO sessions VALUES (?, ?, ?)", (token_hash(session), name, expires + SESSION_AGE))
        return session, public(current)

    def identity(self, session):
        key = token_hash(session)
        if not key or not self.enabled:
            return None
        with self.connect() as db:
            row = db.execute("""SELECT a.username, a.role, a.enabled FROM sessions s
                                JOIN accounts a ON a.username = s.username
                                WHERE s.token_hash = ? AND s.expires > ? AND a.enabled = 1""",
                             (key, int(time.time()))).fetchone()
            return public(row) if row else None

    def logout(self, session):
        key = token_hash(session)
        if key and self.enabled:
            with self.connect(write=True) as db:
                db.execute("DELETE FROM sessions WHERE token_hash = ?", (key,))
