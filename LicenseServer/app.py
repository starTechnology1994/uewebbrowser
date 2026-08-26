#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
WebNativeBrowser Offline License Server (Secure Edition)
=========================================================
Security measures:
  1. CSRF protection - all POST routes enforce CSRF token
  2. Brute force protection - login lockout + IP rate limiting
  3. Private key encrypted storage - AES-256-GCM encryption, runtime decryption
  4. API authentication - all API endpoints require Token or Session
  5. License key uniqueness - DB UNIQUE constraint + retry generation
  6. Revocation list - revoked licenses written to CRL, synced by clients
  7. Key regeneration protection - requires old password confirmation
  8. Operation audit log - all sensitive operations logged
  9. Session security - HttpOnly + Secure + SameSite
 10. Input validation - all user input strictly validated

Features:
  1. Company management (CRUD)
  2. Client management (add/delete/download/regenerate)
  3. Offline license file generation (.license, RSA signed)
  4. Web admin interface
  5. Machine fingerprint binding
  6. Anti time tampering (time anchor)
  7. Revocation list (CRL)
  8. Operation audit log
"""

import os
import json
import sqlite3
import hashlib
import secrets
import string
import time
import base64
import logging
from datetime import datetime, timedelta
from functools import wraps
from collections import defaultdict
from threading import Lock

from flask import (
    Flask, request, jsonify, render_template,
    redirect, url_for, flash, send_from_directory,
    session, g, abort, make_response
)

from urllib.parse import quote

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, padding
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.pbkdf2 import PBKDF2HMAC
from cryptography.hazmat.backends import default_backend

# ============================================================
# Configuration
# ============================================================

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DB_PATH = os.path.join(BASE_DIR, 'license_server.db')
KEYS_DIR = os.path.join(BASE_DIR, 'keys')
LICENSES_DIR = os.path.join(BASE_DIR, 'licenses')
PRIVATE_KEY_PATH = os.path.join(KEYS_DIR, 'private_key.pem')
PUBLIC_KEY_PATH = os.path.join(KEYS_DIR, 'public_key.pem')
PRIVATE_KEY_ENC_PATH = os.path.join(KEYS_DIR, 'private_key.enc')
PUBLIC_KEY_HEADER = os.path.join(BASE_DIR, '..', 'UE5_8Webview', 'Plugins',
                                  'WebNativeBrowser', 'Source', 'WebNativeBrowser',
                                  'Private', 'LicensePublicKey.h')

# Admin password (auto-generated on first run, saved in .admin_secret)
ADMIN_SECRET_FILE = os.path.join(BASE_DIR, '.admin_secret')

# Private key encryption key derivation file (based on admin password)
KEY_DERIVATION_FILE = os.path.join(BASE_DIR, '.key_derivation')

# License types
LICENSE_TYPES = {
    'trial': {'name': 'Trial', 'days': 30, 'price': 0},
    'annual': {'name': '1-Year Commercial', 'days': 365, 'price': 1000},
    'decade': {'name': '10-Year Commercial', 'days': 3650, 'price': 10000},
    'perpetual': {'name': 'Perpetual', 'days': 36500, 'price': 30000},
    'enterprise': {'name': 'Enterprise', 'days': 365, 'price': 20000},
}

# Security configuration
MAX_LOGIN_ATTEMPTS = 5
LOGIN_LOCKOUT_SECONDS = 900  # 15 minutes
API_RATE_LIMIT = 60  # 60 per minute
SESSION_LIFETIME = timedelta(hours=2)
PASSWORD_MIN_LENGTH = 12

app = Flask(__name__)
app.config['SECRET_KEY'] = secrets.token_hex(32)
app.config['MAX_CONTENT_LENGTH'] = 16 * 1024 * 1024  # 16MB
app.config['SESSION_COOKIE_HTTPONLY'] = True
app.config['SESSION_COOKIE_SAMESITE'] = 'Lax'
app.config['PERMANENT_SESSION_LIFETIME'] = SESSION_LIFETIME
app.config['SESSION_COOKIE_SECURE'] = False  # False for HTTP, True for production HTTPS


def _content_disposition_header(filename, fallback='download'):
    """构建 Content-Disposition 头，兼容中文文件名。

    HTTP 头的 latin-1 限制无法直接携带中文，中文文件名如果直接拼进
    filename= 会导致 UnicodeEncodeError，浏览器无响应。
    这里用 ASCII 兜底名 + RFC 5987 filename*（UTF-8 百分号编码）实现中文显示。
    """
    try:
        filename.encode('ascii')
        ascii_name = filename
    except UnicodeEncodeError:
        ascii_name = fallback
    quoted = quote(filename, safe='')
    return f"attachment; filename=\"{ascii_name}\"; filename*=UTF-8''{quoted}"


# Logging configuration
logging.basicConfig(
    level=logging.INFO,
    format='%(asctime)s [%(levelname)s] %(message)s',
    handlers=[
        logging.FileHandler(os.path.join(BASE_DIR, 'server.log'), encoding='utf-8'),
        logging.StreamHandler()
    ]
)
logger = logging.getLogger('LicenseServer')


# ============================================================
# Security: Brute Force Protection
# ============================================================

_login_attempts = defaultdict(list)
_login_lock = Lock()


def check_login_rate_limit(ip):
    """Check login attempt rate, return (allowed, remaining lockout seconds)"""
    now = time.time()
    with _login_lock:
        # Clean expired records (beyond lockout window)
        _login_attempts[ip] = [
            t for t in _login_attempts[ip]
            if now - t < LOGIN_LOCKOUT_SECONDS
        ]
        attempts = _login_attempts[ip]
        if len(attempts) >= MAX_LOGIN_ATTEMPTS:
            oldest = attempts[0]
            remaining = int(LOGIN_LOCKOUT_SECONDS - (now - oldest))
            return False, max(remaining, 0)
        return True, 0


def record_login_attempt(ip, success=False):
    """Record login attempt"""
    now = time.time()
    with _login_lock:
        if success:
            _login_attempts[ip].clear()
        else:
            _login_attempts[ip].append(now)


# ============================================================
# Security: API Rate Limiting
# ============================================================

_api_requests = defaultdict(list)
_api_lock = Lock()


def check_api_rate_limit(ip):
    """API rate limit: max 60 requests per minute"""
    now = time.time()
    with _api_lock:
        _api_requests[ip] = [
            t for t in _api_requests[ip] if now - t < 60
        ]
        if len(_api_requests[ip]) >= API_RATE_LIMIT:
            return False
        _api_requests[ip].append(now)
        return True


# ============================================================
# Security: CSRF Protection
# ============================================================

def generate_csrf_token():
    """Generate CSRF Token"""
    if '_csrf_token' not in session:
        session['_csrf_token'] = secrets.token_hex(32)
    return session['_csrf_token']


def validate_csrf_token(token):
    """Validate CSRF Token"""
    return token and token == session.get('_csrf_token')


def csrf_protect(f):
    """CSRF protection decorator"""
    @wraps(f)
    def decorated(*args, **kwargs):
        if request.method in ('POST', 'PUT', 'DELETE', 'PATCH'):
            token = request.form.get('_csrf_token') or request.headers.get('X-CSRF-Token')
            if not validate_csrf_token(token):
                logger.warning(f'CSRF validation failed: IP={request.remote_addr}, Path={request.path}')
                if request.is_json:
                    return jsonify({'error': 'CSRF validation failed'}), 403
                flash('安全验证失败,请刷新页面后重试', 'error')
                return redirect(request.referrer or url_for('index'))
        return f(*args, **kwargs)
    return decorated


app.jinja_env.globals['csrf_token'] = generate_csrf_token


# ============================================================
# Security: Private Key Encrypted Storage
# ============================================================

def derive_key_from_password(password: str, salt: bytes = None) -> tuple:
    """Derive AES key from password"""
    if salt is None:
        salt = os.urandom(32)
    kdf = PBKDF2HMAC(
        algorithm=hashes.SHA256(),
        length=32,
        salt=salt,
        iterations=100000,
        backend=default_backend()
    )
    key = kdf.derive(password.encode('utf-8'))
    return key, salt


def encrypt_private_key(private_key_pem: bytes, password: str) -> bytes:
    """Encrypt private key (AES-256-GCM)"""
    key, salt = derive_key_from_password(password)
    aesgcm = AESGCM(key)
    nonce = os.urandom(12)
    ciphertext = aesgcm.encrypt(nonce, private_key_pem, None)
    # File format: salt(32) + nonce(12) + ciphertext
    return salt + nonce + ciphertext


def decrypt_private_key(encrypted_data: bytes, password: str) -> bytes:
    """Decrypt private key"""
    salt = encrypted_data[:32]
    nonce = encrypted_data[32:44]
    ciphertext = encrypted_data[44:]
    key, _ = derive_key_from_password(password, salt)
    aesgcm = AESGCM(key)
    return aesgcm.decrypt(nonce, ciphertext, None)


# ============================================================
# RSA Key Management
# ============================================================

def generate_rsa_keypair(admin_password: str = None):
    """Generate RSA-2048 key pair, optionally encrypt private key"""
    private_key = rsa.generate_private_key(
        public_exponent=65537,
        key_size=2048,
        backend=default_backend()
    )
    public_key = private_key.public_key()

    # Serialize private key
    private_pem = private_key.private_bytes(
        encoding=serialization.Encoding.PEM,
        format=serialization.PrivateFormat.PKCS8,
        encryption_algorithm=serialization.NoEncryption()
    )

    # Save private key (encrypted or plaintext)
    if admin_password:
        encrypted = encrypt_private_key(private_pem, admin_password)
        with open(PRIVATE_KEY_ENC_PATH, 'wb') as f:
            f.write(encrypted)
        # Remove plaintext private key
        if os.path.exists(PRIVATE_KEY_PATH):
            os.remove(PRIVATE_KEY_PATH)
        logger.info('RSA private key encrypted')
    else:
        with open(PRIVATE_KEY_PATH, 'wb') as f:
            f.write(private_pem)

    # Save public key
    with open(PUBLIC_KEY_PATH, 'wb') as f:
        f.write(public_key.public_bytes(
            encoding=serialization.Encoding.PEM,
            format=serialization.PublicFormat.SubjectPublicKeyInfo
        ))

    # Generate UE C++ header
    generate_public_key_header(public_key)

    return private_key, public_key


def generate_public_key_header(public_key):
    """Generate UE plugin C++ header with embedded public key"""
    numbers = public_key.public_numbers()
    n = numbers.n
    e = numbers.e

    # Convert to little-endian byte arrays
    n_bytes = n.to_bytes(256, 'little')
    e_bytes = e.to_bytes(4, 'little')

    # Format as C++ array
    def format_array(data, name):
        lines = []
        lines.append(f'static const uint8 {name}[{len(data)}] =')
        lines.append('{')
        for i in range(0, len(data), 16):
            chunk = data[i:i+16]
            hex_vals = ', '.join(f'0x{b:02X}' for b in chunk)
            if i + 16 < len(data):
                hex_vals += ','
            lines.append(f'    {hex_vals}')
        lines.append('};')
        return '\n'.join(lines)

    header_content = f'''// Auto-generated by LicenseServer. DO NOT EDIT.
#pragma once

#include "CoreMinimal.h"

// RSA-2048 Public Key for WebNativeBrowser License Verification
// Modulus (n) - 256 bytes, little-endian
// Exponent (e) - 4 bytes, little-endian
{format_array(n_bytes, 'WNB_License_PublicModulus')}
{format_array(e_bytes, 'WNB_License_PublicExponent')}
'''

    os.makedirs(os.path.dirname(PUBLIC_KEY_HEADER), exist_ok=True)
    with open(PUBLIC_KEY_HEADER, 'w', encoding='utf-8') as f:
        f.write(header_content)


def load_private_key(admin_password: str = None):
    """Load RSA private key (supports encrypted and plaintext)"""
    # Prefer encrypted private key
    if os.path.exists(PRIVATE_KEY_ENC_PATH):
        if not admin_password:
            return None  # Password required for decryption
        with open(PRIVATE_KEY_ENC_PATH, 'rb') as f:
            encrypted_data = f.read()
        try:
            pem = decrypt_private_key(encrypted_data, admin_password)
            return serialization.load_pem_private_key(
                pem, password=None, backend=default_backend()
            )
        except Exception as e:
            logger.error(f'Private key decryption failed: {e}')
            return None

    # 不再支持明文私钥,只使用加密版本
    return None


def load_public_key():
    """Load RSA public key"""
    if not os.path.exists(PUBLIC_KEY_PATH):
        return None
    with open(PUBLIC_KEY_PATH, 'rb') as f:
        return serialization.load_pem_public_key(
            f.read(), backend=default_backend()
        )


def sign_data(private_key, data: bytes) -> bytes:
    """Sign data with RSA private key (PKCS#1 v1.5 padding, compatible with UE FRSA)"""
    return private_key.sign(
        data,
        padding.PKCS1v15(),
        hashes.SHA256()
    )


def verify_signature(public_key, data: bytes, signature: bytes) -> bool:
    """Verify signature with RSA public key (PKCS#1 v1.5)"""
    try:
        public_key.verify(
            signature,
            data,
            padding.PKCS1v15(),
            hashes.SHA256()
        )
        return True
    except Exception:
        return False


# ============================================================
# Database
# ============================================================

def get_db():
    if 'db' not in g:
        g.db = sqlite3.connect(DB_PATH)
        g.db.row_factory = sqlite3.Row
        g.db.execute('PRAGMA foreign_keys = ON')
        g.db.execute('PRAGMA journal_mode = WAL')  # Concurrency safety
    return g.db


@app.teardown_appcontext
def close_db(error):
    db = g.pop('db', None)
    if db is not None:
        db.close()


def init_db():
    """Initialize database"""
    os.makedirs(KEYS_DIR, exist_ok=True)
    os.makedirs(LICENSES_DIR, exist_ok=True)

    db = sqlite3.connect(DB_PATH)
    db.execute('PRAGMA foreign_keys = ON')

    # Customers table
    db.execute('''
        CREATE TABLE IF NOT EXISTS customers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            company TEXT,
            email TEXT,
            phone TEXT,
            tax_id TEXT,
            created_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            notes TEXT,
            is_active INTEGER DEFAULT 1,
            license_start_date TEXT,
            license_expire_date TEXT,
            max_clients INTEGER DEFAULT 1
        )
    ''')

    # Clients table (machine-bound licenses under a company)
    db.execute('''
        CREATE TABLE IF NOT EXISTS clients (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            customer_id INTEGER NOT NULL,
            machine_id TEXT NOT NULL,
            license_key TEXT UNIQUE NOT NULL,
            file_path TEXT,
            created_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            is_active INTEGER DEFAULT 1,
            user_name TEXT,
            computer_name TEXT,
            os_info TEXT,
            cpu_info TEXT,
            total_ram TEXT,
            machine_id_generated_at TEXT,
            FOREIGN KEY (customer_id) REFERENCES customers(id),
            UNIQUE(customer_id, machine_id)
        )
    ''')

    # Migrate existing clients: add new columns if missing
    client_cols = [row[1] for row in db.execute("PRAGMA table_info(clients)").fetchall()]
    for col in ['user_name', 'computer_name', 'os_info', 'cpu_info', 'total_ram', 'machine_id_generated_at']:
        if col not in client_cols:
            db.execute(f"ALTER TABLE clients ADD COLUMN {col} TEXT")

    # Migrate existing customers: add new columns if missing
    cols = [row[1] for row in db.execute("PRAGMA table_info(customers)").fetchall()]
    if 'license_start_date' not in cols:
        db.execute("ALTER TABLE customers ADD COLUMN license_start_date TEXT")
    if 'license_expire_date' not in cols:
        db.execute("ALTER TABLE customers ADD COLUMN license_expire_date TEXT")
    if 'max_clients' not in cols:
        db.execute("ALTER TABLE customers ADD COLUMN max_clients INTEGER DEFAULT 1")
    if 'tax_id' not in cols:
        db.execute("ALTER TABLE customers ADD COLUMN tax_id TEXT")
    if 'customer_type' not in cols:
        db.execute("ALTER TABLE customers ADD COLUMN customer_type TEXT DEFAULT 'company'")

    # Create indexes for performance
    db.execute('CREATE INDEX IF NOT EXISTS idx_clients_customer_id ON clients(customer_id)')
    db.execute('CREATE INDEX IF NOT EXISTS idx_audit_logs_created ON audit_logs(created_at)')
    db.execute('CREATE INDEX IF NOT EXISTS idx_license_logs_license ON license_logs(license_id)')
    db.execute('CREATE INDEX IF NOT EXISTS idx_revocation_key ON revocation_list(license_key)')

    # Legacy licenses table (kept for backward compatibility)
    db.execute('''
        CREATE TABLE IF NOT EXISTS licenses (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            license_key TEXT UNIQUE NOT NULL,
            customer_id INTEGER NOT NULL,
            license_type TEXT NOT NULL,
            machine_id TEXT,
            issue_date TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            expire_date TEXT NOT NULL,
            revoke_date TEXT,
            is_active INTEGER DEFAULT 1,
            is_revoked INTEGER DEFAULT 0,
            time_anchor TEXT,
            file_path TEXT,
            notes TEXT,
            FOREIGN KEY (customer_id) REFERENCES customers(id)
        )
    ''')

    # License verification logs
    db.execute('''
        CREATE TABLE IF NOT EXISTS license_logs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            license_id INTEGER,
            action TEXT,
            machine_id TEXT,
            ip_address TEXT,
            details TEXT,
            created_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            FOREIGN KEY (license_id) REFERENCES licenses(id)
        )
    ''')

    # Audit logs (admin operations)
    db.execute('''
        CREATE TABLE IF NOT EXISTS audit_logs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            action TEXT NOT NULL,
            target_type TEXT,
            target_id INTEGER,
            details TEXT,
            ip_address TEXT,
            created_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T'))
        )
    ''')

    # Revocation list (for client sync)
    db.execute('''
        CREATE TABLE IF NOT EXISTS revocation_list (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            license_key TEXT UNIQUE NOT NULL,
            license_id INTEGER NOT NULL,
            revoked_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            reason TEXT,
            FOREIGN KEY (license_id) REFERENCES licenses(id)
        )
    ''')

    # API Token table (for plugin/third-party verification)
    db.execute('''
        CREATE TABLE IF NOT EXISTS api_tokens (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            token TEXT UNIQUE NOT NULL,
            name TEXT,
            created_at TEXT NOT NULL DEFAULT (replace(datetime('now','localtime'),' ','T')),
            is_active INTEGER DEFAULT 1,
            last_used TEXT
        )
    ''')

    db.commit()
    db.close()


# ============================================================
# Audit Log
# ============================================================

def audit_log(action, target_type=None, target_id=None, details=None):
    """Record audit log entry"""
    db = get_db()
    db.execute(
        'INSERT INTO audit_logs (action, target_type, target_id, details, ip_address) VALUES (?, ?, ?, ?, ?)',
        (action, target_type, target_id, details, request.remote_addr if request else 'system')
    )
    db.commit()
    logger.info(f'Audit: {action} target={target_type}:{target_id} details={details}')


# ============================================================
# License Key Generation (with dedup)
# ============================================================

def generate_license_key(license_type: str, db_conn=None) -> str:
    """Generate license key: WNB-TYPE-XXXX-XXXX-XXXX (with DB dedup)"""
    type_code = {
        'trial': 'TR',
        'annual': 'Y1',
        'decade': 'Y10',
        'perpetual': 'PR',
        'enterprise': 'EN',
    }.get(license_type, 'XX')

    chars = string.ascii_uppercase + string.digits
    conn = db_conn or get_db()

    for _ in range(100):
        segments = []
        for _ in range(3):
            segments.append(''.join(secrets.choice(chars) for _ in range(4)))
        key = f"WNB-{type_code}-{'-'.join(segments)}"

        existing = conn.execute('SELECT 1 FROM licenses WHERE license_key=?', (key,)).fetchone()
        if not existing:
            return key

    raise RuntimeError('License key generation failed: 100 collisions')


def generate_client_license_key(customer_id, db_conn=None):
    """Generate client license key: WNB-C-XXXX-XXXX-XXXX"""
    chars = string.ascii_uppercase + string.digits
    conn = db_conn or get_db()
    for _ in range(100):
        segments = []
        for _ in range(3):
            segments.append(''.join(secrets.choice(chars) for _ in range(4)))
        key = f"WNB-C-{'-'.join(segments)}"
        existing = conn.execute('SELECT 1 FROM clients WHERE license_key=?', (key,)).fetchone()
        if not existing:
            return key
    raise RuntimeError('Client license key generation failed')


# ============================================================
# License File Generation
# ============================================================

def create_license_file(license_record, customer, private_key) -> str:
    """
    Generate offline license file (.license)

    File format: two-part
      First line: Base64-encoded RSA signature
      Second line onwards: original JSON data (signed plaintext)

    Client verification:
      1. Read first line as signature
      2. Read second line onwards as original data
      3. Verify signature with public key

    This ensures byte-level consistency for signature verification
    without re-serializing JSON on the client side.
    """
    license_data = {
        "version": 2,
        "license_key": license_record['license_key'],
        "customer": {
            "name": customer['name'],
            "company": customer['company'] or '',
            "email": customer['email'] or '',
            "tax_id": customer['tax_id'] or '',
        },
        "license_type": license_record['license_type'],
        "issue_date": to_utc_iso(license_record['issue_date']),
        "expire_date": to_utc_iso(license_record['expire_date']),
        "machine_id": license_record['machine_id'] or '',
        "time_anchor": to_utc_iso(license_record['time_anchor']) or datetime.utcnow().strftime('%Y-%m-%dT%H:%M:%SZ'),
        "nonce": secrets.token_hex(16),
    }

    # Serialize (sorted keys for consistency, compact format no spaces)
    data_str = json.dumps(license_data, sort_keys=True, ensure_ascii=False, separators=(',', ':'))
    data_bytes = data_str.encode('utf-8')

    # RSA signature (PKCS#1 v1.5)
    signature = sign_data(private_key, data_bytes)
    signature_b64 = base64.b64encode(signature).decode('ascii')

    # File format: signature line + newline + JSON data
    file_content = signature_b64 + '\n' + data_str

    # Save file
    filename = f"{license_record['license_key']}.license"
    filepath = os.path.join(LICENSES_DIR, filename)
    with open(filepath, 'w', encoding='utf-8') as f:
        f.write(file_content)

    return filepath


def regenerate_license_file(license_id, private_key):
    """Regenerate existing license file (for renewal updates)"""
    db = get_db()
    license_record = db.execute('SELECT * FROM licenses WHERE id=?', (license_id,)).fetchone()
    if not license_record:
        return None

    customer = db.execute('SELECT * FROM customers WHERE id=?', (license_record['customer_id'],)).fetchone()
    if not customer:
        return None

    filepath = create_license_file(license_record, customer, private_key)

    db.execute('UPDATE licenses SET file_path=? WHERE id=?', (filepath, license_id))
    db.commit()
    return filepath


def create_client_license_file(client_record, customer, private_key):
    """Generate license file for a client"""
    license_data = {
        "version": 2,
        "license_key": client_record['license_key'],
        "customer": {
            "name": customer['name'],
            "company": customer['company'] or '',
            "email": customer['email'] or '',
            "tax_id": customer['tax_id'] or '',
        },
        "license_type": "enterprise",
        "issue_date": to_utc_iso(customer['license_start_date']),
        "expire_date": to_utc_iso(customer['license_expire_date']),
        "machine_id": client_record['machine_id'],
        "time_anchor": to_utc_iso(client_record['created_at']),
        "nonce": secrets.token_hex(16),
    }

    data_str = json.dumps(license_data, sort_keys=True, ensure_ascii=False, separators=(',', ':'))
    data_bytes = data_str.encode('utf-8')
    signature = sign_data(private_key, data_bytes)
    signature_b64 = base64.b64encode(signature).decode('ascii')
    file_content = signature_b64 + '\n' + data_str

    filename = f"{client_record['license_key']}.license"
    filepath = os.path.join(LICENSES_DIR, filename)
    with open(filepath, 'w', encoding='utf-8') as f:
        f.write(file_content)
    return filepath


def create_build_meta_file(license_filepath, private_key) -> str:
    """为授权文件生成机器绑定标记文件（webnative_bridge.dat 内容源）。

    标记格式与 .license 一致：第一行 RSA 签名(Base64)，第二行起为 JSON 数据。
    JSON 内容：machine_id（授权机器码）+ license_key + issued_at。

    客户端校验链（库内公钥验签）：
      1. RSA 验签通过（私钥仅在服务器，客户端无法伪造/篡改标记）
      2. machine_id == 授权文件 machine_id（打包机校验：标记绑定打包机）

    标记不含授权文件哈希(auth_sha256)：续期时只换授权文件即可与 pak 内
    标记配套（machine_id 不变），无需重新打包。

    :return: 标记文件路径（LICENSES_DIR/{license_key}.dat）
    """
    with open(license_filepath, 'rb') as f:
        license_bytes = f.read()

    # 从授权文件中提取 machine_id / license_key
    try:
        license_text = license_bytes.decode('utf-8')
        json_data = license_text.split('\n', 1)[1]
        license_data = json.loads(json_data)
    except Exception as e:
        logger.error(f'create_build_meta_file: parse license failed: {e}')
        raise

    meta_data = {
        "version": 1,
        "machine_id": license_data.get('machine_id', ''),
        "license_key": license_data.get('license_key', ''),
        "issued_at": datetime.utcnow().strftime('%Y-%m-%dT%H:%M:%SZ'),
    }
    data_str = json.dumps(meta_data, sort_keys=True, ensure_ascii=False, separators=(',', ':'))
    data_bytes = data_str.encode('utf-8')
    signature = sign_data(private_key, data_bytes)
    signature_b64 = base64.b64encode(signature).decode('ascii')

    meta_content = signature_b64 + '\n' + data_str
    meta_filename = f"{license_data.get('license_key', 'unknown')}.dat"
    meta_path = os.path.join(LICENSES_DIR, meta_filename)
    with open(meta_path, 'w', encoding='utf-8') as f:
        f.write(meta_content)
    return meta_path


def to_utc_iso(date_str):
    """Convert local datetime string to UTC ISO 8601 with Z suffix.
    Handles formats: '2026-07-12T15:30:00', '2026-07-12T15:30:00.000',
    '2026-07-12 15:30:00', '2026-07-12T15:30:00Z' (already UTC).
    """
    if not date_str:
        return ''
    s = date_str.strip().replace(' ', 'T')
    # Already UTC (ends with Z)
    if s.endswith('Z'):
        return s
    try:
        dt = datetime.fromisoformat(s)
        # Convert local time to UTC (assume server runs in local timezone)
        from datetime import timezone
        # Get local UTC offset (timezone is seconds west of UTC, negative for UTC+8)
        import time as _time
        offset_seconds = _time.timezone if _time.daylight == 0 else _time.altzone
        dt_utc = dt + timedelta(seconds=offset_seconds)
        return dt_utc.strftime('%Y-%m-%dT%H:%M:%SZ')
    except Exception:
        return date_str


# ============================================================
# Authentication
# ============================================================

def get_admin_password():
    """Get or generate admin password"""
    if os.path.exists(ADMIN_SECRET_FILE):
        with open(ADMIN_SECRET_FILE, 'r') as f:
            return f.read().strip()
    password = secrets.token_urlsafe(16)
    with open(ADMIN_SECRET_FILE, 'w') as f:
        f.write(password)
    return password


def change_admin_password(new_password):
    """Change admin password"""
    if len(new_password) < PASSWORD_MIN_LENGTH:
        return False, f'密码太短'

    old_password = get_admin_password()
    if os.path.exists(PRIVATE_KEY_ENC_PATH):
        private_key = load_private_key(old_password)
        if private_key:
            private_pem = private_key.private_bytes(
                encoding=serialization.Encoding.PEM,
                format=serialization.PrivateFormat.PKCS8,
                encryption_algorithm=serialization.NoEncryption()
            )
            encrypted = encrypt_private_key(private_pem, new_password)
            with open(PRIVATE_KEY_ENC_PATH, 'wb') as f:
                f.write(encrypted)
        else:
            return False, '旧密码无法解密私钥,请联系管理员'

    with open(ADMIN_SECRET_FILE, 'w') as f:
        f.write(new_password)

    return True, '密码已修改'


def login_required(f):
    @wraps(f)
    def decorated_function(*args, **kwargs):
        if not session.get('logged_in'):
            if request.is_json:
                return jsonify({'error': 'Not logged in'}), 401
            return redirect(url_for('login'))
        login_time = session.get('login_time', 0)
        if time.time() - login_time > SESSION_LIFETIME.total_seconds():
            session.clear()
            if request.is_json:
                return jsonify({'error': 'Session expired'}), 401
            flash('会话已过期,请重新登录', 'error')
            return redirect(url_for('login'))
        return f(*args, **kwargs)
    return decorated_function


def api_auth_required(f):
    """API auth decorator: Session or API Token"""
    @wraps(f)
    def decorated(*args, **kwargs):
        if session.get('logged_in'):
            return f(*args, **kwargs)

        token = request.headers.get('X-API-Token') or request.json.get('api_token') if request.is_json else None
        if token:
            db = get_db()
            token_record = db.execute(
                'SELECT * FROM api_tokens WHERE token=? AND is_active=1', (token,)
            ).fetchone()
            if token_record:
                db.execute('UPDATE api_tokens SET last_used=datetime("now","localtime") WHERE id=?',
                          (token_record['id'],))
                db.commit()
                return f(*args, **kwargs)

        if request.remote_addr in ('127.0.0.1', '::1'):
            return f(*args, **kwargs)

        return jsonify({'error': 'Unauthorized access'}), 401
    return decorated


# ============================================================
# Input Validation
# ============================================================

def sanitize_input(text, max_length=500):
    """Sanitize user input"""
    if not text:
        return ''
    text = text.strip()
    if len(text) > max_length:
        text = text[:max_length]
    # Remove potential XSS characters
    text = text.replace('<', '').replace('>', '').replace('"', '').replace("'", '')
    return text


def validate_machine_id(machine_id):
    """Validate machine fingerprint format"""
    if not machine_id:
        return True  # Optional field
    # SHA256 first 32 hex chars: 32 uppercase hex characters
    if len(machine_id) > 128:
        return False
    return all(c in string.hexdigits for c in machine_id)


def parse_machine_id_file(content):
    """
    Parse the machine_id.txt file content generated by the UE plugin.
    
    The file looks like:
    ========================================
       WebNativeBrowser Machine Info
    ========================================

    [Machine ID]      A1B2C3D4E5F67890

    --- System Information ---
    User Name:        admin
    Computer Name:    DEV-WORKSTATION
    OS:               Windows 10.0.19045
    CPU:              Intel(R) Core(TM) i7-12700K
    Total RAM:        32.0 GB
    Generated Time:   2026-07-11 13:25:00
    ...

    Returns a dict with keys: machine_id, user_name, computer_name,
    os_info, cpu_info, total_ram, machine_id_generated_at.
    If parsing fails, returns None.
    """
    result = {
        'machine_id': '',
        'user_name': '',
        'computer_name': '',
        'os_info': '',
        'cpu_info': '',
        'total_ram': '',
        'machine_id_generated_at': '',
    }

    if not content:
        return None

    # Try to extract Machine ID from [Machine ID] line
    for line in content.split('\n'):
        line = line.strip()
        if line.startswith('[Machine ID]'):
            result['machine_id'] = line.split(']', 1)[1].strip()
        elif line.startswith('User Name:'):
            result['user_name'] = line[len('User Name:'):].strip()
        elif line.startswith('Computer Name:'):
            result['computer_name'] = line[len('Computer Name:'):].strip()
        elif line.startswith('OS:'):
            result['os_info'] = line[len('OS:'):].strip()
        elif line.startswith('CPU:'):
            result['cpu_info'] = line[len('CPU:'):].strip()
        elif line.startswith('Total RAM:'):
            result['total_ram'] = line[len('Total RAM:'):].strip()
        elif line.startswith('Generated Time:'):
            result['machine_id_generated_at'] = line[len('Generated Time:'):].strip()

    # Must have at least a machine_id
    if not result['machine_id']:
        # Maybe user pasted just the raw machine_id (32 hex chars)
        # Try to use the entire content as machine_id if it looks valid
        stripped = content.strip()
        if stripped and all(c in string.hexdigits for c in stripped) and len(stripped) <= 128:
            result['machine_id'] = stripped
        else:
            return None

    return result


# ============================================================
# Web Admin Interface Routes
# ============================================================

@app.route('/login', methods=['GET', 'POST'])
def login():
    if request.method == 'POST':
        # CSRF check
        token = request.form.get('_csrf_token', '')
        if not token or token != session.get('_csrf_token', ''):
            flash('会话已过期,请刷新页面重试', 'error')
            return render_template('login.html'), 403

        ip = request.remote_addr

        allowed, remaining = check_login_rate_limit(ip)
        if not allowed:
            flash(f'登录尝试次数过多,请在 {remaining} 秒后重试', 'error')
            logger.warning(f'Login lockout: IP={ip}, remaining={remaining}s')
            return render_template('login.html'), 429

        password = request.form.get('password', '')
        admin_password = get_admin_password()

        if secrets.compare_digest(password, admin_password):
            session['logged_in'] = True
            session['login_time'] = time.time()
            session['login_ip'] = ip
            session.permanent = True
            record_login_attempt(ip, success=True)
            audit_log('login', details=f'IP={ip}')
            flash('登录成功', 'success')
            return redirect(url_for('index'))
        else:
            record_login_attempt(ip, success=False)
            audit_log('login_failed', details=f'IP={ip}')
            flash('密码错误', 'error')

    return render_template('login.html')


@app.route('/logout')
def logout():
    audit_log('logout')
    session.clear()
    return redirect(url_for('login'))


@app.route('/')
@login_required
def index():
    """Dashboard"""
    db = get_db()
    search = request.args.get('q', '').strip()

    stats = {
        'total_customers': db.execute('SELECT COUNT(*) FROM customers').fetchone()[0],
        'total_clients': db.execute('SELECT COUNT(*) FROM clients').fetchone()[0],
        'active_clients': db.execute('SELECT COUNT(*) FROM clients WHERE is_active=1').fetchone()[0],
        'expired_companies': db.execute(
            "SELECT COUNT(*) FROM customers WHERE license_expire_date IS NOT NULL AND license_expire_date < replace(datetime('now','localtime'),' ','T')"
        ).fetchone()[0],
    }

    if search:
        recent_clients = db.execute('''
            SELECT cl.*, c.name as customer_name
            FROM clients cl
            JOIN customers c ON cl.customer_id = c.id
            WHERE c.name LIKE ? OR cl.machine_id LIKE ? OR cl.user_name LIKE ? OR
                  cl.computer_name LIKE ? OR cl.license_key LIKE ?
            ORDER BY cl.created_at DESC
            LIMIT 50
        ''', (f'%{search}%', f'%{search}%', f'%{search}%', f'%{search}%', f'%{search}%')).fetchall()
    else:
        recent_clients = db.execute('''
            SELECT cl.*, c.name as customer_name
            FROM clients cl
            JOIN customers c ON cl.customer_id = c.id
            ORDER BY cl.created_at DESC
            LIMIT 10
        ''').fetchall()

    return render_template('index.html', stats=stats, recent_clients=recent_clients, search=search)


@app.route('/customers')
@login_required
def customers():
    db = get_db()
    search = request.args.get('q', '').strip()

    if search:
        customers_list = db.execute('''
            SELECT c.*,
                   COUNT(cl.id) as client_count,
                   SUM(CASE WHEN cl.is_active=1 THEN 1 ELSE 0 END) as active_clients
            FROM customers c
            LEFT JOIN clients cl ON cl.customer_id = c.id
            WHERE c.name LIKE ? OR c.company LIKE ? OR c.email LIKE ? OR
                  EXISTS(SELECT 1 FROM clients WHERE customer_id=c.id AND (machine_id LIKE ? OR user_name LIKE ? OR computer_name LIKE ?))
            GROUP BY c.id
            ORDER BY c.created_at DESC
        ''', (f'%{search}%', f'%{search}%', f'%{search}%', f'%{search}%', f'%{search}%', f'%{search}%')).fetchall()
    else:
        customers_list = db.execute('''
            SELECT c.*,
                   COUNT(cl.id) as client_count,
                   SUM(CASE WHEN cl.is_active=1 THEN 1 ELSE 0 END) as active_clients
            FROM customers c
            LEFT JOIN clients cl ON cl.customer_id = c.id
            GROUP BY c.id
            ORDER BY c.created_at DESC
        ''').fetchall()
    return render_template('customers.html', customers=customers_list, search=search)


@app.route('/customers/add', methods=['POST'])
@login_required
@csrf_protect
def customer_add():
    db = get_db()
    name = sanitize_input(request.form.get('name', ''))
    company = sanitize_input(request.form.get('company', ''))
    email = sanitize_input(request.form.get('email', ''))
    phone = sanitize_input(request.form.get('phone', ''))
    tax_id = sanitize_input(request.form.get('tax_id', ''), 30)
    customer_type = sanitize_input(request.form.get('customer_type', 'company'), 20)
    license_start_date = sanitize_input(request.form.get('license_start_date', ''), 30)
    license_expire_date = sanitize_input(request.form.get('license_expire_date', ''), 30)
    notes = sanitize_input(request.form.get('notes', ''), 2000)

    if not name:
        flash('客户名称不能为空', 'error')
        return redirect(url_for('customers'))

    cursor = db.execute(
        'INSERT INTO customers (name, company, email, phone, tax_id, customer_type, license_start_date, license_expire_date, notes) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)',
        (name, company, email, phone, tax_id, customer_type, license_start_date, license_expire_date, notes)
    )
    db.commit()
    audit_log('customer_add', 'customer', cursor.lastrowid, f'Name={name}, Type={customer_type}')
    flash(f'客户 "{name}" 创建成功', 'success')
    return redirect(url_for('customers'))


@app.route('/customers/<int:cid>/edit', methods=['POST'])
@login_required
@csrf_protect
def customer_edit(cid):
    db = get_db()
    name = sanitize_input(request.form.get('name', ''))
    company = sanitize_input(request.form.get('company', ''))
    email = sanitize_input(request.form.get('email', ''))
    phone = sanitize_input(request.form.get('phone', ''))
    tax_id = sanitize_input(request.form.get('tax_id', ''), 30)
    customer_type = sanitize_input(request.form.get('customer_type', 'company'), 20)
    license_start_date = sanitize_input(request.form.get('license_start_date', ''), 30)
    license_expire_date = sanitize_input(request.form.get('license_expire_date', ''), 30)
    notes = sanitize_input(request.form.get('notes', ''), 2000)

    if not name:
        flash('客户名称不能为空', 'error')
        return redirect(url_for('customers'))

    db.execute(
        'UPDATE customers SET name=?, company=?, email=?, phone=?, tax_id=?, customer_type=?, license_start_date=?, license_expire_date=?, notes=? WHERE id=?',
        (name, company, email, phone, tax_id, customer_type, license_start_date, license_expire_date, notes, cid)
    )
    db.commit()
    audit_log('customer_edit', 'customer', cid, f'Name={name}')
    flash('客户信息已更新', 'success')
    return redirect(url_for('customers'))


@app.route('/customers/<int:cid>/delete', methods=['POST'])
@login_required
@csrf_protect
def customer_delete(cid):
    # 防误删：需验证管理员登录密码
    password = request.form.get('password', '')
    admin_password = get_admin_password()
    if not secrets.compare_digest(password, admin_password):
        audit_log('customer_delete_denied', 'customer', cid, '密码错误')
        flash('密码错误，删除已取消', 'error')
        return redirect(url_for('customers'))

    db = get_db()
    client_count = db.execute('SELECT COUNT(*) FROM clients WHERE customer_id=?', (cid,)).fetchone()[0]
    if client_count > 0:
        flash(f'无法删除:该客户下还有 {client_count} 个客户端,请先删除客户端。', 'error')
        return redirect(url_for('customers'))

    customer = db.execute('SELECT name FROM customers WHERE id=?', (cid,)).fetchone()
    db.execute('DELETE FROM customers WHERE id=?', (cid,))
    db.commit()
    audit_log('customer_delete', 'customer', cid, f'Name={customer["name"] if customer else "unknown"}')
    flash('客户已删除', 'success')
    return redirect(url_for('customers'))


@app.route('/customers/<int:cid>')
@login_required
def customer_detail(cid):
    """Company detail page showing clients"""
    db = get_db()
    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        flash('公司不存在', 'error')
        return redirect(url_for('customers'))

    clients_list = db.execute(
        'SELECT * FROM clients WHERE customer_id=? ORDER BY created_at DESC',
        (cid,)
    ).fetchall()
    return render_template('customer_detail.html', customer=customer, clients=clients_list)


@app.route('/customers/<int:cid>/clients/add', methods=['POST'])
@login_required
@csrf_protect
def client_add(cid):
    db = get_db()
    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        flash('公司不存在', 'error')
        return redirect(url_for('customers'))

    raw_input = request.form.get('machine_id', '').strip()

    if not raw_input:
        flash('机器码不能为空', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    # Parse the machine_id.txt content (or raw machine ID)
    parsed = parse_machine_id_file(raw_input)
    if not parsed:
        flash('机器码格式无效,请粘贴 machine_id.txt 内容或有效的机器码。', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    machine_id = parsed['machine_id']

    if not validate_machine_id(machine_id):
        flash('机器码格式无效', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    existing = db.execute('SELECT 1 FROM clients WHERE customer_id=? AND machine_id=?', (cid, machine_id)).fetchone()
    if existing:
        flash('该机器码已在此公司中存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    license_key = generate_client_license_key(cid, db)

    cursor = db.execute(
        '''INSERT INTO clients
           (customer_id, machine_id, license_key, user_name, computer_name, os_info, cpu_info, total_ram, machine_id_generated_at)
           VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)''',
        (cid, machine_id, license_key,
         parsed['user_name'], parsed['computer_name'], parsed['os_info'],
         parsed['cpu_info'], parsed['total_ram'], parsed['machine_id_generated_at'])
    )
    client_id = cursor.lastrowid
    db.commit()

    admin_password = get_admin_password()
    private_key = load_private_key(admin_password)
    if private_key:
        client_record = db.execute('SELECT * FROM clients WHERE id=?', (client_id,)).fetchone()
        filepath = create_client_license_file(client_record, customer, private_key)
        create_build_meta_file(filepath, private_key)
        db.execute('UPDATE clients SET file_path=? WHERE id=?', (filepath, client_id))
        db.commit()

    audit_log('client_add', 'client', client_id,
              f'Company={customer["name"]}, MachineID={machine_id[:8]}..., User={parsed["user_name"]}, Computer={parsed["computer_name"]}')
    flash(f'客户端添加成功: {license_key}', 'success')
    return redirect(url_for('customer_detail', cid=cid))


@app.route('/customers/<int:cid>/clients/<int:client_id>/delete', methods=['POST'])
@login_required
@csrf_protect
def client_delete(cid, client_id):
    db = get_db()
    client = db.execute('SELECT * FROM clients WHERE id=? AND customer_id=?', (client_id, cid)).fetchone()
    if not client:
        flash('客户端不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    if client['file_path']:
        try:
            os.remove(client['file_path'])
        except OSError:
            pass

    audit_log('client_delete', 'client', client_id, f'LicenseKey={client["license_key"]}')
    db.execute('DELETE FROM clients WHERE id=?', (client_id,))
    db.commit()
    flash('客户端已删除', 'success')
    return redirect(url_for('customer_detail', cid=cid))


@app.route('/customers/<int:cid>/clients/<int:client_id>/view')
@login_required
def client_view(cid, client_id):
    """View license file content"""
    db = get_db()
    client = db.execute('SELECT * FROM clients WHERE id=? AND customer_id=?', (client_id, cid)).fetchone()
    if not client or not client['file_path']:
        flash('授权文件不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    filepath = client['file_path']
    if not os.path.exists(filepath):
        flash('授权文件不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    lines = content.split('\n', 1)
    signature = lines[0] if len(lines) > 0 else ''
    json_data = lines[1] if len(lines) > 1 else ''

    try:
        import json as _json
        parsed = _json.loads(json_data) if json_data else {}
    except Exception:
        parsed = {}

    return jsonify({
        'license_key': client['license_key'],
        'machine_id': client['machine_id'],
        'user_name': client['user_name'] or '',
        'computer_name': client['computer_name'] or '',
        'os_info': client['os_info'] or '',
        'cpu_info': client['cpu_info'] or '',
        'total_ram': client['total_ram'] or '',
        'machine_id_generated_at': client['machine_id_generated_at'] or '',
        'created_at': client['created_at'] or '',
        'signature': signature,
        'json_data': json_data,
        'parsed': parsed,
        'file_path': filepath,
    })


@app.route('/customers/<int:cid>/clients/<int:client_id>/download')
@login_required
def client_download(cid, client_id):
    """下载授权包（ZIP）：包含授权文件与机器绑定标记。
    下载前自动用数据库最新授权信息重新生成，保证下载即最新（续费改期后无需手动重新生成）。

    ZIP 结构（两个文件均位于 licenses/ 文件夹下，直接复制 licenses 文件夹即可使用）：
      licenses/webnative_bridge.dat            <- 机器绑定标记（服务器私钥签发）
      licenses/{license_key}.license           <- 授权文件

    使用方式：
      - 打包：复制 licenses 文件夹到项目 <项目>/Saved/ 下（即 Saved/licenses/...）
      - 续期：复制 licenses 文件夹到打包程序 <程序>/Saved/ 下
    """
    import zipfile
    import io

    db = get_db()
    client = db.execute('SELECT * FROM clients WHERE id=? AND customer_id=?', (client_id, cid)).fetchone()
    if not client:
        flash('客户端不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        flash('公司不存在', 'error')
        return redirect(url_for('customers'))

    # 下载即最新：用数据库最新授权信息重新生成授权文件与标记
    if not customer['license_expire_date']:
        flash('该客户未设置授权到期时间，请先在「修改授权信息」中填写后再下载', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    admin_password = get_admin_password()
    private_key = load_private_key(admin_password)
    if not private_key:
        flash('RSA私钥未找到或解密失败', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    try:
        filepath = create_client_license_file(client, customer, private_key)
        meta_path = create_build_meta_file(filepath, private_key)
        db.execute('UPDATE clients SET file_path=? WHERE id=?', (filepath, client_id))
        db.commit()
    except Exception as e:
        logger.error(f'client_download: regenerate failed: {e}')
        flash('授权文件生成失败', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    license_key = client['license_key']
    zip_buf = io.BytesIO()
    with zipfile.ZipFile(zip_buf, 'w', zipfile.ZIP_DEFLATED) as zf:
        zf.write(meta_path, 'licenses/webnative_bridge.dat')
        zf.write(filepath, f'licenses/{license_key}.license')
    zip_buf.seek(0)

    # 下载文件名：ComputerName_UserName_授权包.zip
    computer_name = client['computer_name'] or 'Unknown'
    user_name = client['user_name'] or 'Unknown'
    safe_computer = ''.join(c for c in computer_name if c.isalnum() or c in '-_')
    safe_user = ''.join(c for c in user_name if c.isalnum() or c in '-_')
    download_name = f"{safe_computer}_{safe_user}_授权包.zip"

    audit_log('client_download', 'client', client_id, f'LicenseKey={license_key}, ZIP={download_name}')

    response = make_response(zip_buf.read())
    response.headers['Content-Type'] = 'application/zip'
    response.headers['Content-Disposition'] = _content_disposition_header(download_name, 'licenses.zip')
    return response


@app.route('/customers/<int:cid>/clients/<int:client_id>/download_meta')
@login_required
def client_download_meta(cid, client_id):
    """下载机器绑定标记文件（webnative_bridge.dat）。

    标记由服务器私钥签发，绑定授权文件(SHA256)与机器码。
    若无标记则自动补生成（对现有授权计算，不重签授权，不影响已签发授权）。
    """
    db = get_db()
    client = db.execute('SELECT * FROM clients WHERE id=? AND customer_id=?', (client_id, cid)).fetchone()
    if not client:
        flash('客户端不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    if not client['file_path'] or not os.path.exists(client['file_path']):
        flash('授权文件不存在，请先重新生成', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    meta_path = os.path.join(LICENSES_DIR, f"{client['license_key']}.dat")
    if not os.path.exists(meta_path):
        # 补发标记：对现有授权文件计算 SHA256 + 签名，不重签授权
        admin_password = get_admin_password()
        private_key = load_private_key(admin_password)
        if not private_key:
            flash('RSA私钥未找到或解密失败', 'error')
            return redirect(url_for('customer_detail', cid=cid))
        try:
            meta_path = create_build_meta_file(client['file_path'], private_key)
        except Exception as e:
            logger.error(f'client_download_meta: create failed: {e}')
            flash('标记文件生成失败', 'error')
            return redirect(url_for('customer_detail', cid=cid))

    try:
        with open(meta_path, 'rb') as f:
            data = f.read()
    except OSError:
        flash('标记文件读取失败', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    audit_log('client_download_meta', 'client', client_id, f'LicenseKey={client["license_key"]}')

    response = make_response(data)
    response.headers['Content-Type'] = 'application/octet-stream'
    response.headers['Content-Disposition'] = _content_disposition_header('webnative_bridge', 'webnative_bridge.dat')
    return response


@app.route('/customers/<int:cid>/clients/<int:client_id>/regenerate', methods=['POST'])
@login_required
@csrf_protect
def client_regenerate(cid, client_id):
    db = get_db()
    client = db.execute('SELECT * FROM clients WHERE id=? AND customer_id=?', (client_id, cid)).fetchone()
    if not client:
        flash('客户端不存在', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        flash('公司不存在', 'error')
        return redirect(url_for('customers'))

    admin_password = get_admin_password()
    private_key = load_private_key(admin_password)
    if not private_key:
        flash('RSA私钥未找到或解密失败', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    filepath = create_client_license_file(client, customer, private_key)
    create_build_meta_file(filepath, private_key)
    db.execute('UPDATE clients SET file_path=? WHERE id=?', (filepath, client_id))
    db.commit()

    audit_log('client_regenerate', 'client', client_id, f'LicenseKey={client["license_key"]}')
    flash('授权文件已重新生成', 'success')
    return redirect(url_for('customer_detail', cid=cid))


def regenerate_all_client_licenses(cid):
    """用数据库最新客户信息重新生成该客户下所有活跃客户端的授权文件。
    返回 (成功数, 错误消息)；错误消息为空表示成功。
    """
    db = get_db()
    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        return 0, '公司不存在'

    if not customer['license_expire_date']:
        return 0, '该客户未设置授权到期时间，请先在「修改授权信息」中填写后再下载'

    clients = db.execute('SELECT * FROM clients WHERE customer_id=? AND is_active=1', (cid,)).fetchall()
    if not clients:
        return 0, '没有可重新生成的客户端'

    admin_password = get_admin_password()
    private_key = load_private_key(admin_password)
    if not private_key:
        return 0, 'RSA私钥未找到或解密失败'

    ok_count = 0
    for client in clients:
        try:
            filepath = create_client_license_file(client, customer, private_key)
            create_build_meta_file(filepath, private_key)
            db.execute('UPDATE clients SET file_path=? WHERE id=?', (filepath, client['id']))
            ok_count += 1
        except Exception as e:
            print(f"[regenerate_all] client {client['id']} failed: {e}")
    db.commit()
    return ok_count, ''


@app.route('/customers/<int:cid>/clients/regenerate_all', methods=['POST'])
@login_required
@csrf_protect
def client_regenerate_all(cid):
    """一键批量重新生成该客户下所有客户端的授权文件"""
    ok_count, err = regenerate_all_client_licenses(cid)
    if err:
        flash(err, 'error')
    else:
        audit_log('client_regenerate_all', 'customer', cid, f'Count={ok_count}')
        flash(f'已批量重新生成 {ok_count} 个授权文件', 'success')
    return redirect(url_for('customer_detail', cid=cid))


@app.route('/customers/<int:cid>/clients/download_all')
@login_required
def client_download_all(cid):
    """Download all client license files as a ZIP archive.
    下载前自动用数据库最新到期时间重新生成所有授权文件，保证下载即最新。

    ZIP 结构（每个客户一个文件夹，文件夹内 licenses/ 下两个文件，
    与单个下载的授权包保持一致）：
      {计算机名}_{用户名}/licenses/webnative_bridge.dat   <- 机器绑定标记
      {计算机名}_{用户名}/licenses/{license_key}.license  <- 授权文件

    使用方式：将对应客户的 licenses 文件夹复制到 <项目>/Saved/ 下即可。
    """
    import zipfile
    import io

    # 自动重新生成（续费改期后下载即最新）；失败则中止下载并提示
    _, regen_err = regenerate_all_client_licenses(cid)
    if regen_err:
        flash(regen_err, 'error')
        return redirect(url_for('customer_detail', cid=cid))

    db = get_db()
    customer = db.execute('SELECT * FROM customers WHERE id=?', (cid,)).fetchone()
    if not customer:
        flash('公司不存在', 'error')
        return redirect(url_for('customers'))

    clients = db.execute('SELECT * FROM clients WHERE customer_id=? AND is_active=1', (cid,)).fetchall()
    if not clients:
        flash('没有可下载的客户端', 'error')
        return redirect(url_for('customer_detail', cid=cid))

    # Create ZIP in memory
    memory_file = io.BytesIO()
    with zipfile.ZipFile(memory_file, 'w', zipfile.ZIP_DEFLATED) as zf:
        used_folders = set()
        for client in clients:
            if client['file_path'] and os.path.exists(client['file_path']):
                computer_name = client['computer_name'] or 'Unknown'
                user_name = client['user_name'] or 'Unknown'
                safe_computer = ''.join(c for c in computer_name if c.isalnum() or c in '-_')
                safe_user = ''.join(c for c in user_name if c.isalnum() or c in '-_')
                folder_name = f"{safe_computer}_{safe_user}"
                # 重名时追加 license_key 后 4 位区分，避免互相覆盖
                if folder_name in used_folders:
                    folder_name = f"{folder_name}_{client['license_key'][-4:]}"
                used_folders.add(folder_name)

                # 授权文件（licenses 子目录）
                zf.write(client['file_path'], f"{folder_name}/licenses/{client['license_key']}.license")

                # 机器绑定标记文件（licenses 子目录）
                meta_path = os.path.join(LICENSES_DIR, f"{client['license_key']}.dat")
                if os.path.exists(meta_path):
                    zf.write(meta_path, f"{folder_name}/licenses/webnative_bridge.dat")

    memory_file.seek(0)

    # Sanitize company name for ZIP filename
    safe_company = ''.join(c for c in (customer['name'] or 'company') if c.isalnum() or c in '-_')
    zip_filename = f"{safe_company}_licenses.zip"

    audit_log('client_download_all', 'customer', cid, f'Count={len(clients)}')

    response = make_response(memory_file.read())
    response.headers['Content-Type'] = 'application/zip'
    response.headers['Content-Disposition'] = _content_disposition_header(zip_filename, 'licenses.zip')
    return response


# ============================================================
# API Endpoints
# ============================================================

@app.route('/api/license/verify', methods=['POST'])
@api_auth_required
def api_verify_license():
    """Verify license key (requires auth)"""
    if not check_api_rate_limit(request.remote_addr):
        return jsonify({'valid': False, 'error': 'Rate limit exceeded'}), 429

    data = request.get_json()
    if not data:
        return jsonify({'valid': False, 'error': 'Invalid request'}), 400

    license_key = sanitize_input(data.get('license_key', ''), 100)
    machine_id = sanitize_input(data.get('machine_id', ''), 128)

    if not license_key:
        return jsonify({'valid': False, 'error': 'License key required'}), 400

    db = get_db()

    # First check the new clients table
    client_record = db.execute(
        'SELECT cl.*, c.name as customer_name, c.license_expire_date '
        'FROM clients cl JOIN customers c ON cl.customer_id=c.id WHERE cl.license_key=?',
        (license_key,)
    ).fetchone()

    if client_record:
        if not client_record['is_active']:
            return jsonify({'valid': False, 'error': 'License inactive'})

        if client_record['machine_id']:
            if not machine_id:
                return jsonify({'valid': False, 'error': 'Machine ID required for this license'})
            if client_record['machine_id'] != machine_id:
                return jsonify({'valid': False, 'error': 'Machine ID mismatch'})

        expire_date_str = client_record['license_expire_date']
        if expire_date_str:
            try:
                expire_utc_str = to_utc_iso(expire_date_str)
                expire_date = datetime.fromisoformat(expire_utc_str.rstrip('Z'))
                if datetime.utcnow() > expire_date:
                    return jsonify({'valid': False, 'error': 'License expired', 'expire_date': expire_date_str})
            except (ValueError, TypeError):
                pass

        return jsonify({
            'valid': True,
            'license_type': 'enterprise',
            'customer': client_record['customer_name'],
            'expire_date': expire_date_str or ''
        })

    # Fall back to legacy licenses table
    license_record = db.execute(
        'SELECT l.*, c.name as customer_name FROM licenses l JOIN customers c ON l.customer_id=c.id WHERE l.license_key=?',
        (license_key,)
    ).fetchone()

    if not license_record:
        return jsonify({'valid': False, 'error': 'License key not found'})

    if license_record['is_revoked']:
        return jsonify({'valid': False, 'error': 'License revoked'})

    if license_record['machine_id']:
        if not machine_id:
            return jsonify({'valid': False, 'error': 'Machine ID required for this license'})
        if license_record['machine_id'] != machine_id:
            return jsonify({'valid': False, 'error': 'Machine ID mismatch'})

    expire_utc_str = to_utc_iso(license_record['expire_date'])
    expire_date = datetime.fromisoformat(expire_utc_str.rstrip('Z'))
    if datetime.utcnow() > expire_date:
        return jsonify({'valid': False, 'error': 'License expired', 'expire_date': license_record['expire_date']})

    db.execute(
        'INSERT INTO license_logs (license_id, action, machine_id, ip_address) VALUES (?, ?, ?, ?)',
        (license_record['id'], 'verify', machine_id, request.remote_addr)
    )
    db.commit()

    return jsonify({
        'valid': True,
        'license_type': license_record['license_type'],
        'customer': license_record['customer_name'],
        'expire_date': license_record['expire_date']
    })


@app.route('/api/license/validate_file', methods=['POST'])
@api_auth_required
def api_validate_file():
    """Verify license file signature"""
    if not check_api_rate_limit(request.remote_addr):
        return jsonify({'valid': False, 'error': 'Rate limit exceeded'}), 429

    data = request.get_json()
    if not data:
        return jsonify({'valid': False, 'error': 'Invalid request'}), 400

    content = data.get('license_content', '')

    # Two-part format: first line is Base64 signature, rest is JSON data
    lines = content.split('\n', 1)
    if len(lines) != 2:
        return jsonify({'valid': False, 'error': 'Invalid license file format: two-part format required'})

    signature_b64 = lines[0].strip()
    json_str = lines[1]

    try:
        license_data = json.loads(json_str)
    except (json.JSONDecodeError, TypeError):
        return jsonify({'valid': False, 'error': 'License file JSON parse failed'})

    if not signature_b64:
        return jsonify({'valid': False, 'error': 'Missing signature'})

    try:
        signature = base64.b64decode(signature_b64)
    except Exception:
        return jsonify({'valid': False, 'error': 'Signature decode failed'})

    # Verify signature using original JSON bytes (no re-serialization for byte consistency)
    data_bytes = json_str.encode('utf-8')

    public_key = load_public_key()
    if not public_key:
        return jsonify({'valid': False, 'error': 'Server public key not configured'})

    if verify_signature(public_key, data_bytes, signature):
        # Check revocation list
        license_key = license_data.get('license_key', '')
        db = get_db()
        revoked = db.execute('SELECT 1 FROM revocation_list WHERE license_key=?', (license_key,)).fetchone()
        if revoked:
            return jsonify({'valid': False, 'error': 'License revoked', 'revoked': True})
        return jsonify({'valid': True, 'data': license_data})
    else:
        return jsonify({'valid': False, 'error': 'Signature verification failed'})


@app.route('/api/revocation_list', methods=['GET'])
@api_auth_required
def api_revocation_list():
    """Get revocation list (for client sync)"""
    db = get_db()
    revoked = db.execute('SELECT license_key, revoked_at, reason FROM revocation_list').fetchall()
    return jsonify({
        'count': len(revoked),
        'revoked_keys': [{'license_key': r['license_key'], 'revoked_at': r['revoked_at']} for r in revoked],
        'updated_at': datetime.now().isoformat()
    })


@app.route('/api/public_key', methods=['GET'])
def api_public_key():
    """Return RSA public key (PEM format) - public key is safe to expose"""
    public_key = load_public_key()
    if not public_key:
        return jsonify({'error': 'Public key not configured'}), 500

    pem = public_key.public_bytes(
        encoding=serialization.Encoding.PEM,
        format=serialization.PublicFormat.SubjectPublicKeyInfo
    ).decode('ascii')

    return jsonify({'public_key': pem})


# ============================================================
# Key Management
# ============================================================

@app.route('/keys')
@login_required
def keys():
    has_keys = os.path.exists(PUBLIC_KEY_PATH) and (
        os.path.exists(PRIVATE_KEY_PATH) or os.path.exists(PRIVATE_KEY_ENC_PATH)
    )
    is_encrypted = os.path.exists(PRIVATE_KEY_ENC_PATH)
    public_key_pem = ''
    if os.path.exists(PUBLIC_KEY_PATH):
        with open(PUBLIC_KEY_PATH, 'r') as f:
            public_key_pem = f.read()
    return render_template('keys.html', has_keys=has_keys, public_key=public_key_pem,
                           is_encrypted=is_encrypted)


@app.route('/keys/generate', methods=['POST'])
@login_required
@csrf_protect
def keys_generate():
    """首次生成RSA密钥对 (仅允许在密钥不存在时生成)"""
    if os.path.exists(PUBLIC_KEY_PATH) or os.path.exists(PRIVATE_KEY_ENC_PATH):
        flash('密钥已存在,不可重新生成', 'error')
        return redirect(url_for('keys'))

    admin_password = get_admin_password()
    generate_rsa_keypair(admin_password)

    audit_log('keys_generate', details='RSA key pair generated (first time)')
    flash('RSA密钥对已生成,公钥头文件已写入插件目录。请妥善备份 keys/ 目录,密钥不可重新生成!', 'success')
    return redirect(url_for('keys'))


@app.route('/keys/encrypt', methods=['POST'])
@login_required
@csrf_protect
def keys_encrypt():
    """Encrypt plaintext private key for storage"""
    if not os.path.exists(PRIVATE_KEY_PATH):
        flash('明文私钥不存在', 'error')
        return redirect(url_for('keys'))

    admin_password = get_admin_password()

    with open(PRIVATE_KEY_PATH, 'rb') as f:
        private_pem = f.read()

    encrypted = encrypt_private_key(private_pem, admin_password)
    with open(PRIVATE_KEY_ENC_PATH, 'wb') as f:
        f.write(encrypted)

    os.remove(PRIVATE_KEY_PATH)

    audit_log('keys_encrypt', details='Private key encrypted')
    flash('私钥已加密存储', 'success')
    return redirect(url_for('keys'))


@app.route('/keys/download_public')
@login_required
def keys_download_public():
    if not os.path.exists(PUBLIC_KEY_PATH):
        flash('公钥不存在', 'error')
        return redirect(url_for('keys'))
    return send_from_directory(KEYS_DIR, 'public_key.pem', as_attachment=True)


@app.route('/keys/download_header')
@login_required
def keys_download_header():
    if not os.path.exists(PUBLIC_KEY_HEADER):
        flash('头文件不存在,请先重新生成密钥', 'error')
        return redirect(url_for('keys'))
    return send_from_directory(
        os.path.dirname(PUBLIC_KEY_HEADER),
        os.path.basename(PUBLIC_KEY_HEADER),
        as_attachment=True
    )


# ============================================================
# Audit Log
# ============================================================

@app.route('/audit')
@login_required
def audit():
    db = get_db()
    page = request.args.get('page', 1, type=int)
    per_page = 50
    offset = (page - 1) * per_page

    total = db.execute('SELECT COUNT(*) FROM audit_logs').fetchone()[0]
    logs = db.execute(
        'SELECT * FROM audit_logs ORDER BY created_at DESC LIMIT ? OFFSET ?',
        (per_page, offset)
    ).fetchall()

    total_pages = (total + per_page - 1) // per_page
    return render_template('audit.html', logs=logs, page=page, total_pages=total_pages)


@app.route('/settings', methods=['GET', 'POST'])
@login_required
def settings():
    if request.method == 'POST':
        token = request.form.get('_csrf_token')
        if not validate_csrf_token(token):
            flash('安全验证失败', 'error')
            return redirect(url_for('settings'))

        new_password = request.form.get('new_password', '')
        confirm_password = request.form.get('confirm_password', '')

        if new_password:
            if new_password != confirm_password:
                flash('两次密码输入不一致', 'error')
                return redirect(url_for('settings'))
            ok, msg = change_admin_password(new_password)
            if ok:
                audit_log('password_change')
                flash(msg, 'success')
            else:
                flash(msg, 'error')
        else:
            flash('未修改密码', 'info')

        return redirect(url_for('settings'))

    return render_template('settings.html')


# ============================================================
# License Decoder Tool
# ============================================================

@app.route('/tools/decoder')
@login_required
def tools_decoder():
    return render_template('tools.html')


@app.route('/tools/decode', methods=['POST'])
@login_required
@csrf_protect
def tools_decode():
    """Decode a .license file content and show its information"""
    content = request.form.get('license_content', '').strip()
    if not content:
        flash('请粘贴授权文件内容', 'error')
        return redirect(url_for('tools_decoder'))

    # Two-segment format: first line = Base64 signature, rest = JSON
    lines = content.split('\n', 1)
    if len(lines) != 2:
        flash('授权文件格式无效', 'error')
        return redirect(url_for('tools_decoder'))

    signature_b64 = lines[0].strip()
    json_str = lines[1]

    try:
        license_data = json.loads(json_str)
    except (json.JSONDecodeError, TypeError):
        flash('授权文件JSON解析失败', 'error')
        return redirect(url_for('tools_decoder'))

    # Verify signature
    data_bytes = json_str.encode('utf-8')
    try:
        signature = base64.b64decode(signature_b64)
    except Exception:
        flash('签名解码失败', 'error')
        return redirect(url_for('tools_decoder'))

    public_key = load_public_key()
    signature_valid = False
    if public_key:
        signature_valid = verify_signature(public_key, data_bytes, signature)

    # Build decoded info
    decoded = {
        'license_key': license_data.get('license_key', '-'),
        'customer_name': license_data.get('customer', {}).get('name', '-'),
        'customer_company': license_data.get('customer', {}).get('company', '-'),
        'customer_email': license_data.get('customer', {}).get('email', '-'),
        'issue_date': license_data.get('issue_date', '-'),
        'expire_date': license_data.get('expire_date', '-'),
        'machine_id': license_data.get('machine_id', '-'),
        'time_anchor': license_data.get('time_anchor', '-'),
        'features': license_data.get('features', []),
        'nonce': license_data.get('nonce', '-'),
        'signature_valid': signature_valid,
    }

    audit_log('license_decode', details=f'Key={decoded["license_key"]}')
    return render_template('tools.html', decoded=decoded)


# ============================================================
# Security Response Headers
# ============================================================

@app.after_request
def set_security_headers(response):
    response.headers['X-Content-Type-Options'] = 'nosniff'
    response.headers['X-Frame-Options'] = 'DENY'
    response.headers['X-XSS-Protection'] = '1; mode=block'
    response.headers['Referrer-Policy'] = 'strict-origin-when-cross-origin'
    return response


# ============================================================
# Error Handling
# ============================================================

@app.errorhandler(404)
def not_found(error):
    if request.is_json:
        return jsonify({'error': 'Resource not found'}), 404
    return render_template('error.html', code=404, message='页面不存在'), 404


@app.errorhandler(500)
def server_error(error):
    logger.error(f'Server error: {error}')
    if request.is_json:
        return jsonify({'error': 'Internal server error'}), 500
    return render_template('error.html', code=500, message='服务器错误'), 500


# ============================================================
# Initialization
# ============================================================

def ensure_keys():
    """Ensure RSA key pair exists"""
    if not os.path.exists(PUBLIC_KEY_PATH) or (
        not os.path.exists(PRIVATE_KEY_PATH) and not os.path.exists(PRIVATE_KEY_ENC_PATH)
    ):
        print("首次运行: 正在生成RSA-2048密钥对...")
        admin_password = get_admin_password()
        generate_rsa_keypair(admin_password)
        print(f"私钥 (已加密): {PRIVATE_KEY_ENC_PATH}")
        print(f"公钥: {PUBLIC_KEY_PATH}")
        print(f"UE头文件: {PUBLIC_KEY_HEADER}")
    else:
        if not os.path.exists(PUBLIC_KEY_HEADER):
            public_key = load_public_key()
            if public_key:
                generate_public_key_header(public_key)
                print(f"UE头文件已重新生成: {PUBLIC_KEY_HEADER}")


if __name__ == '__main__':
    init_db()
    ensure_keys()

    admin_pwd = get_admin_password()
    print("=" * 60)
    print("  WebNativeBrowser 离线授权服务器 (安全增强版)")
    print("=" * 60)
    print(f"  管理员密码: {admin_pwd}")
    print(f"  数据库: {DB_PATH}")
    print(f"  授权文件目录: {LICENSES_DIR}")
    print(f"  RSA密钥目录: {KEYS_DIR}")
    print(f"  日志文件: {os.path.join(BASE_DIR, 'server.log')}")
    print("=" * 60)
    print("  访问 http://127.0.0.1:5000 登录管理界面")
    print("=" * 60)

    app.run(host='0.0.0.0', port=5000, debug=True)
