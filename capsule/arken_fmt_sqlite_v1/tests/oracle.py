"""Independent oracle for arken_fmt_sqlite_v1, using Python's own sqlite3 module.

  oracle.py fixtures DIR   build databases in DIR, each with a .expect dump beside it
  oracle.py dump FILE      print the dump of one database

The dump is what `arken-fmt-sqlite-sqlite_tests --dump FILE` prints: for every ordinary table in
schema order "T <hex name> <rows> <hex column>...", then one line per row with one token per cell.
"""
import os
import sqlite3
import struct
import sys


def token(value):
    if value is None:
        return "N"
    if isinstance(value, int):
        return "I%d" % value
    if isinstance(value, float):
        return "R" + struct.pack(">d", value).hex()
    if isinstance(value, bytes):
        return "B" + value.hex()
    return "S" + value.encode("utf-8", "replace").hex()


def dump(path, out):
    db = sqlite3.connect("file:%s?mode=ro&immutable=1" % path, uri=True)
    collations(db)
    db.text_factory = lambda raw: raw.decode("utf-8", "replace")
    names = [(n, sql) for n, sql in db.execute("SELECT name, sql FROM sqlite_schema WHERE type='table' ORDER BY rowid")
             if not n.lower().startswith("sqlite_") and not sql.lower().startswith("create virtual")]
    for name, sql in names:
        scan = "NOT INDEXED"
        if "without rowid" in sql.lower():  # before SQLite 3.51 NOT INDEXED may still scan a covering index
            key = db.execute("SELECT name FROM pragma_index_list(?) WHERE origin='pk'", (name,)).fetchone()
            if key:
                scan = 'INDEXED BY "%s"' % key[0].replace('"', '""')
        cursor = db.execute('SELECT * FROM "%s" %s' % (name.replace('"', '""'), scan))
        columns = [c[0] for c in cursor.description]
        rows = cursor.fetchall()
        out.write("T %s %d %s\n" % (name.encode().hex(), len(rows), " ".join(c.encode().hex() for c in columns)))
        for row in rows:
            out.write(" ".join(token(v) for v in row) + "\n")
    db.close()


def collations(db):
    """Collations other programs define; the capsule does not know them."""
    for name in ("zed", "LOCALIZED", "UNICODE", "PHONEBOOK"):
        db.create_collation(name, lambda a, b: (a > b) - (a < b))


def unchecked(path):
    """Turns the tree of table t (root page 2) into 17 levels that each point 40 times or more at the next."""
    with open(path, "rb") as file:
        data = bytearray(file.read())
    page = lambda number: slice((number - 1) * 512, number * 512)
    root = bytes(data[page(2)])
    assert root[0] == 5
    cells = struct.unpack(">H", root[3:5])[0]
    assert cells >= 40
    leaves = [i for i in range(3, len(data) // 512 + 1) if data[(i - 1) * 512] == 13]
    chain = [2] + leaves[:17]
    for number, target in zip(chain, chain[1:]):
        level = bytearray(root)
        for i in range(cells):
            at = struct.unpack(">H", root[12 + 2 * i:14 + 2 * i])[0]
            level[at:at + 4] = struct.pack(">I", target)
        level[8:12] = struct.pack(">I", target)
        data[page(number)] = level
    with open(path, "wb") as file:
        file.write(data)


def build(directory, name, statements, before=(), after=None):
    path = os.path.join(directory, name + ".db")
    db = sqlite3.connect(path, isolation_level=None)
    collations(db)
    db.create_function("nosuch", 1, lambda a: a, deterministic=True)
    for sql in before:
        db.execute(sql).fetchall()
    db.execute("BEGIN")
    for entry in statements:
        if isinstance(entry, str):
            db.execute(entry)
        else:
            db.executemany(entry[0], entry[1])
    db.execute("COMMIT")
    for sql in after or ():
        db.execute(sql).fetchall()
    db.close()
    for extra in ("-wal", "-shm", "-journal"):
        if os.path.exists(path + extra):
            os.remove(path + extra)
    return path


def fixtures(directory):
    values = [(i, v) for i, v in enumerate([
        None, 0, 1, -1, 127, 128, 32767, 32768, 8388608, 2147483648, 140737488355328, 2**63 - 1, -2**63,
        0.0, -0.5, 0.1, 1e300, 5e-324, 1e20, 123456789.125, float("inf"), float("-inf"),
        "", "plain", "caf\u00e9 \u4e2d\u6587 \U0001f600", 'quote " comma , line\nbreak', "nul\0inside", "1.50",
        b"", b"\x00\x01\xfe\xff", bytes(range(256)) * 40, "x" * 20000])]
    typed = ["CREATE TABLE t(id INTEGER PRIMARY KEY, v)", ("INSERT INTO t VALUES(?,?)", values)]
    for size in (512, 1024, 4096, 65536):
        build(directory, "page%d" % size, typed, ["PRAGMA page_size=%d" % size])
    for encoding in ("UTF-16le", "UTF-16be"):
        build(directory, encoding.lower(), typed, ["PRAGMA encoding='%s'" % encoding])
    build(directory, "wal", typed, ["PRAGMA journal_mode=WAL"], ["PRAGMA wal_checkpoint(TRUNCATE)"])
    build(directory, "autovacuum", typed + ["DELETE FROM t WHERE id%3=0"], ["PRAGMA auto_vacuum=FULL"])
    build(directory, "freelist", ["CREATE TABLE a(x)", ("INSERT INTO a VALUES(?)", [("y" * 900,)] * 500), "CREATE TABLE b(x)",
                                  "INSERT INTO b VALUES(1)"], after=["DROP TABLE a"])
    build(directory, "names", ['CREATE TABLE "a ""quoted"" name"("col ""x""" TEXT, "select" INT, "\u540d")',
                               'INSERT INTO "a ""quoted"" name" VALUES(1, 2, 3)', "CREATE TABLE [select]([from])",
                               'INSERT INTO "select" VALUES(9)', 'CREATE TABLE "x; DROP TABLE y"(a)', "CREATE TABLE \"\"(a)",
                               'CREATE TABLE "sqlit_e"(a)'])
    build(directory, "shapes", [
        "CREATE TABLE w(a TEXT, b INT, c, PRIMARY KEY(b, a)) WITHOUT ROWID",
        ("INSERT INTO w VALUES(?,?,?)", [("k%d" % (i * 7919 % 1000), i % 10, i) for i in range(1000)]),
        "CREATE TABLE g(a INT, v AS (a*2), s TEXT AS (printf('%05d', a) || upper('x')) STORED, j AS (json_extract('{\"k\":' || a || '}', '$.k')) NOT NULL)",
        ("INSERT INTO g(a) VALUES(?)", [(i,) for i in range(50)]),
        "CREATE TABLE s(i INTEGER, r REAL, t TEXT, b BLOB, y ANY) STRICT",
        ("INSERT INTO s VALUES(?,?,?,?,?)", [(1, 2.0, "x", b"y", 3.5), (None, None, None, None, None)]),
        "CREATE TABLE added(a)", "INSERT INTO added VALUES(1)", "ALTER TABLE added ADD COLUMN b DEFAULT 'later'",
        "INSERT INTO added VALUES(2, NULL)",
        "CREATE TABLE auto(id INTEGER PRIMARY KEY AUTOINCREMENT, x)", "INSERT INTO auto(x) VALUES('one')",
        "CREATE INDEX ix ON w(c)", "CREATE INDEX part ON w(c) WHERE c>5", "CREATE INDEX expr ON w(lower(a))",
        "CREATE TABLE empty(a, b)", "CREATE TRIGGER tr AFTER INSERT ON empty BEGIN SELECT 1; END",
        "CREATE VIEW v AS SELECT a, count(*) AS n FROM w GROUP BY b ORDER BY b"], after=["ANALYZE"])
    build(directory, "wide", ["CREATE TABLE wide(%s)" % ",".join("c%d" % i for i in range(2000)),
                              ("INSERT INTO wide VALUES(%s)" % ",".join(str(i) for i in range(2000)), [()] * 3)])
    build(directory, "many", ["CREATE TABLE t%d(a, b)" % i for i in range(300)] + ["INSERT INTO t%d VALUES(%d,'r')" % (i, i) for i in range(300)])
    build(directory, "badtext", ["CREATE TABLE t(a)", "INSERT INTO t VALUES(CAST(x'61ff62e282' AS TEXT))",
                                 "INSERT INTO t VALUES(CAST(x'f0908080eda080' AS TEXT))"])
    build(directory, "overflow", ["CREATE TABLE t(a, b)", ("INSERT INTO t VALUES(?,?)", [("z" * n, bytes([n % 256]) * n) for n in (400, 4000, 70000, 900000)])])
    rows = [(i, "name %d" % i, i / 7, None if i % 5 else b"\x01") for i in range(20000)]
    build(directory, "rows", ["CREATE TABLE t(id INTEGER PRIMARY KEY, n TEXT, r REAL, b BLOB)", ("INSERT INTO t VALUES(?,?,?,?)", rows)])
    build(directory, "nocollation", ["CREATE TABLE t(a TEXT COLLATE zed)", "INSERT INTO t VALUES('x')", "CREATE INDEX i ON t(a)",
                                  "CREATE TABLE u(a TEXT COLLATE zed PRIMARY KEY, b) WITHOUT ROWID", "INSERT INTO u VALUES('k', 1), ('j', 2)",
                                  "CREATE VIEW sorted AS SELECT b FROM u ORDER BY b || '' COLLATE zed", "CREATE VIEW plain AS SELECT b FROM u"])
    try:
        build(directory, "fts", ["CREATE VIRTUAL TABLE docs USING fts5(title, body)", "INSERT INTO docs VALUES('a','hello world')",
                                 "CREATE TABLE plain(a)", "INSERT INTO plain VALUES(1)"])
    except sqlite3.OperationalError:
        pass
    for entry in sorted(os.listdir(directory)):
        if entry.endswith(".db"):
            with open(os.path.join(directory, entry[:-3] + ".expect"), "w") as out:
                dump(os.path.join(directory, entry), out)
    # Databases for the C++ tests only.
    views = ["CREATE TABLE t(a, b)", ("INSERT INTO t VALUES(?,?)", [(i, "text %d" % i) for i in range(10)]),
             "CREATE VIEW good AS SELECT a, upper(b) AS u, instr(b, ' ') AS p, replace(b,'t','T') AS r, trim(b,'t') AS m, a||'' AS s FROM t WHERE b LIKE 'text%' AND b GLOB '*[0-6]'",
             "CREATE VIEW nested AS SELECT sum(a) AS total, group_concat(u, '/') AS joined FROM good",
             "CREATE VIEW win AS SELECT a, row_number() OVER (ORDER BY a DESC) AS n FROM t",
             "CREATE VIEW endless AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT count(*) FROM c",
             "CREATE VIEW endless_rows AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT x FROM c",
             "CREATE VIEW costly AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT sum(instr(hex(zeroblob(30000)), hex(zeroblob(29000)) || x)) FROM c",
             "CREATE VIEW alike AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT sum(hex(zeroblob(30000)) LIKE '%0%0%0%0%0%0%0%0%1') FROM c",
             "CREATE VIEW cartesian AS SELECT count(*) AS n FROM t a,t b,t c,t d,t e,t f,t g,t h,t i,t j",
             "CREATE VIEW huge AS SELECT zeroblob(900000000) AS z", "CREATE VIEW big AS SELECT hex(zeroblob(100000)) AS z",
             "CREATE VIEW clock AS SELECT datetime('now') AS n", "CREATE VIEW stamp AS SELECT CURRENT_TIMESTAMP AS n",
             "CREATE VIEW localt AS SELECT datetime(0,'unixepoch','localtime') AS n",
             "CREATE VIEW dates AS SELECT date('2024-02-29','+1 year') AS d, strftime('%Y', 0, 'unixepoch') AS y",
             "CREATE VIEW rnd AS SELECT random() AS n", "CREATE VIEW rndb AS SELECT randomblob(4) AS n",
             "CREATE VIEW each AS SELECT value FROM json_each('[1,2]')", "CREATE VIEW eachcount AS SELECT count(*) FROM json_each('[1,2]')",
             "CREATE VIEW pragcount AS SELECT count(*) FROM pragma_function_list", "CREATE VIEW prag AS SELECT * FROM pragma_function_list",
             "CREATE VIEW jobj AS SELECT json_object('a', 1) AS j", "CREATE VIEW jgroup AS SELECT json_group_array(json(1)) AS j FROM t",
             "CREATE VIEW missing AS SELECT * FROM nowhere", "CREATE VIEW nofunc AS SELECT nosuch(a) FROM t",
             "CREATE VIEW loop AS SELECT * FROM loop",
             "CREATE VIEW dup AS SELECT 1 AS a, 2 AS a, 3 AS A"]
    build(directory, "zviews", views)
    build(directory, "zcost", [
             "CREATE TABLE bulk(id INTEGER PRIMARY KEY, x, z)", ("INSERT INTO bulk VALUES(?,zeroblob(4000000),1)", [(1,), (2,)]),
             "CREATE TABLE many(x)", ("INSERT INTO many VALUES(?)", [("y" * 3000,)] * 4000),
             # One instruction of these visits thousands of pages: a count, and a column behind a long overflow chain.
             "CREATE VIEW recount AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT sum((SELECT n FROM (SELECT count(*) AS n FROM many) WHERE n<>x)) FROM c",
             "CREATE VIEW chain AS WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c) SELECT sum(z) FROM c CROSS JOIN bulk"])
    build(directory, "zempty", ["CREATE VIEW v AS SELECT 1 AS a"])
    build(directory, "znullviolation", ["CREATE TABLE t(a)", "INSERT INTO t VALUES(NULL)"],
          after=["PRAGMA writable_schema=ON", "UPDATE sqlite_schema SET sql='CREATE TABLE t(a NOT NULL)'"])
    build(directory, "zrefusedcolumn", ["CREATE TABLE t(a, j AS (json_object('a', a)))", "INSERT INTO t(a) VALUES(1)"])
    build(directory, "zbomb", ["CREATE TABLE t(a, j AS (length(hex(zeroblob(500000 + a)))))", ("INSERT INTO t(a) VALUES(?)", [(i,) for i in range(1600)])])
    build(directory, "zlongcell", ["CREATE TABLE t(id INTEGER PRIMARY KEY, a TEXT, l AS (length(a)))", ("INSERT INTO t(a) VALUES(?)", [("q%d" % i,) for i in range(30000)]),
                                   "INSERT INTO t(a) VALUES('%s')" % ("w" * 100000)])
    unchecked(build(directory, "zunchecked", ["CREATE TABLE t(x)", ("INSERT INTO t VALUES(?)", [("y" * 300,)] * 3000),
                                              "CREATE TABLE g(a, v AS (nosuch(a)) NOT NULL)"], ["PRAGMA page_size=512"]))
    build(directory, "zindex", ["CREATE TABLE t(a)", ("INSERT INTO t VALUES(?)", [(i,) for i in range(2000)]), "CREATE INDEX i ON t(a)"], ["PRAGMA page_size=512"])


if __name__ == "__main__":
    if sys.argv[1] == "fixtures":
        fixtures(sys.argv[2])
    else:
        dump(sys.argv[2], sys.stdout)
