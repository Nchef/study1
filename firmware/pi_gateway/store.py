"""SQLite 存储层：事件落盘 + 离线缓存 + 查询。

里程碑1：把解析后的事件按 (时间, 来源, 类型, 载荷, 级别) 存库，
Web 看板直接读这张表。SQLite 是单文件，天然满足"离线缓存≥72h"。
"""
import sqlite3
import time

from config import DB_PATH


def init_db():
    conn = sqlite3.connect(DB_PATH)
    c = conn.cursor()
    c.execute(
        """
        CREATE TABLE IF NOT EXISTS events (
            id      INTEGER PRIMARY KEY AUTOINCREMENT,
            ts      REAL,
            src     INTEGER,
            type    INTEGER,
            payload TEXT,
            level   TEXT
        )
        """
    )
    conn.commit()
    conn.close()


def insert_event(src: int, type_: int, payload: bytes, level: str = "info"):
    conn = sqlite3.connect(DB_PATH)
    c = conn.cursor()
    c.execute(
        "INSERT INTO events(ts, src, type, payload, level) VALUES (?,?,?,?,?)",
        (time.time(), src, type_, payload.hex(), level),
    )
    conn.commit()
    conn.close()


def get_recent(limit: int = 50):
    conn = sqlite3.connect(DB_PATH)
    c = conn.cursor()
    rows = c.execute(
        "SELECT id, ts, src, type, payload, level FROM events "
        "ORDER BY id DESC LIMIT ?",
        (limit,),
    ).fetchall()
    conn.close()
    return rows
