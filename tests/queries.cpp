#include "support.hpp"

namespace test {

void run() {
    expect_error(SQLITE_CANTOPEN, "open database", [] { Connection directory("."); });
    expect_error(SQLITE_MISUSE, "NUL", [] { Connection bad(string("a\0b", 3)); });
    Connection db;
    expect_error(SQLITE_MISUSE, "statement", [&] { db.execute("; -- empty\n /* ignored */"); });
    expect_error(SQLITE_MISUSE, "NUL", [&] { db.execute(string("SELECT 1\0;", 10)); });

    const string long_sql = "SELECT 7 plus some invalid SQL";
    CHECK(scalar<int>(db, string_view(long_sql).substr(0, 8)) == 7);
    auto rows = db.execute<int>("CREATE TABLE t(n INTEGER UNIQUE); -- create first\n"
                                "INSERT INTO t VALUES(?); /* ? */ SELECT n + ? FROM t; SELECT ?; ;",
                                2, 3, 9);
    CHECK(rows == std::vector<std::tuple<int>>({{5}, {9}}));
    CHECK(scalar<int>(db, "SELECT :x + :x", 2) == 4);
    CHECK(scalar<int>(db, "SELECT ?2 - ?1", 2, 7) == 5);
    CHECK(scalar<string>(db, "SELECT ';' || ? /* ; */", "ok") == ";ok");
    CHECK(scalar<int>(db, "SELECT 1") == 1);
    CHECK(scalar<int>(db, "SELECT 12") == 12);
    CHECK(scalar<int>(db, "SELECT 1 -- ;") == 1);
    CHECK(scalar<int>(db, "SELECT 1 -- ;\n + 4") == 5);
    for (int i = 0; i < 2; ++i) {
        CHECK(db.execute<int>("SELECT ?; SELECT ?", i, 2).at(1) == std::make_tuple(2));
    }

    const auto args = std::make_tuple(42, string("abc"));
    CHECK(db.execute<int, string>("SELECT ?, ?", args).at(0) == args);
    CHECK(db.execute<int, string>("SELECT ?, ?", std::make_tuple(42, "abc")).at(0) == args);
    int x = 7;
    CHECK(scalar<int>(db, "SELECT ?", std::tie(x)) == 7);

    expect_error(SQLITE_RANGE, "expected 1 parameter(s), got 2",
                 [&] { db.execute("INSERT INTO t VALUES(?); -- tail", 3, 4); });
    expect_error(SQLITE_MISMATCH, "no result columns",
                 [&] { db.execute<int>("INSERT INTO t VALUES(?)", 3); });
    CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 1);
    expect_error(SQLITE_RANGE, "statement 2", [&] { db.execute("SELECT ?; SELECT ?", 1); });
    expect_error(SQLITE_ERROR, "prepare", [&] { db.execute("SELECT 1; SELECT bad_column"); });
    expect_error(SQLITE_MISMATCH, "expected 2 result column",
                 [&] { db.execute<int, int>("SELECT n FROM t WHERE 0"); });
    expect_error(SQLITE_ERROR, "integer overflow",
                 [&] { db.execute("SELECT 1 UNION ALL SELECT abs(-9223372036854775808)"); });

    CHECK(scalar<int>(db, "SELECT * FROM t") == 2);
    db.execute("ALTER TABLE t ADD COLUMN s TEXT DEFAULT 'x'");
    expect_error(SQLITE_MISMATCH, "got 2", [&] { db.execute<int>("SELECT * FROM t"); });
    CHECK(db.execute<int, string>("SELECT * FROM t").at(0) == std::make_tuple(2, "x"));

    // A script can depend on earlier DDL. A semicolon inside a trigger must not split the script.
    db.execute(R"sql(
        CREATE TABLE audit(n);
        CREATE TRIGGER on_insert AFTER INSERT ON t BEGIN
            INSERT INTO audit VALUES(new.n);
            INSERT INTO audit VALUES(new.n + 1);
        END;
        INSERT INTO t(n) VALUES(?);
    )sql",
               8);
    CHECK(scalar<int>(db, "SELECT sum(n) FROM audit") == 17);

    if (sqlite3_libversion_number() >= 3035000) {
        db.execute("CREATE TABLE ledger(amount INTEGER)");
        const auto returning = "INSERT INTO ledger(amount) VALUES(?) RETURNING *";
        CHECK(scalar<int>(db, returning, 1) == 1);
        expect_error(SQLITE_MISMATCH, "got 1", [&] { db.execute<int, int>(returning, 2); });
        db.execute("ALTER TABLE ledger ADD COLUMN currency TEXT DEFAULT 'EUR'");
        expect_error(SQLITE_MISMATCH, "got 2", [&] { db.execute<int>(returning, 3); });
        CHECK(scalar<int>(db, "SELECT count(*) FROM ledger") == 1);
        db.execute("INSERT INTO ledger(amount) VALUES(2), (3) RETURNING amount");
        CHECK(scalar<int>(db, "SELECT count(*) FROM ledger") == 3);
    }

    // A syntax error in the second statement leaves the first plain write intact.
    expect_error(SQLITE_ERROR, "statement 2",
                 [&] { db.execute("INSERT INTO t(n) VALUES(10); SELECT missing_column"); });
    CHECK(scalar<int>(db, "SELECT count(*) FROM t WHERE n=10") == 1);
    expect_error(SQLITE_RANGE, "statement 2",
                 [&] { db.execute_transaction("INSERT INTO t(n) VALUES(11); SELECT ?"); });
    CHECK(scalar<int>(db, "SELECT count(*) FROM t WHERE n=11") == 0);
}

} // namespace test
