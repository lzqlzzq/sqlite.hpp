#include "support.hpp"

namespace test {
using sqlite::unchecked;

void reuse() {
    Connection db;
    using Statement = Connection::Statement;
    static_assert(!std::is_copy_constructible_v<Statement>);
    static_assert(std::is_move_constructible_v<Statement>);
    expect_error(SQLITE_MISUSE, "one SQL statement", [&] { (void)db.prepare("SELECT 1; SELECT 2"); });
    expect_error(SQLITE_ERROR, "prepare", [&] { (void)db.prepare("SELECT missing"); });
    db.execute("CREATE TABLE items(id INTEGER PRIMARY KEY, name TEXT UNIQUE)");
    auto insert = db.prepare(string("INSERT INTO items VALUES(?, ?)"));
    static_assert(std::is_void_v<decltype(insert.execute(1, "a"))>);
    expect_error(SQLITE_MISMATCH, "no result columns", [&] { insert.execute<int>(1, "a"); });
    expect_error(SQLITE_RANGE, "got 1", [&] { insert.execute(1); });
    insert.execute(std::make_tuple(1, string("a")));
    expect_error(SQLITE_CONSTRAINT, "UNIQUE", [&] { insert.execute(2, string("a")); });
    insert.execute(2, string("b"));

    db.execute("PRAGMA count_changes=ON");
    auto changed = db.prepare("INSERT INTO items VALUES(3, 'c')");
    db.execute("PRAGMA count_changes=OFF");
    expect_error(SQLITE_MISMATCH, "no result columns", [&] { changed.execute<int>(); });
    CHECK(scalar<int>(db, "SELECT count(*) FROM items") == 2);

    auto original = db.prepare(" ; SELECT * FROM items WHERE id = ?; -- end");
    auto find = std::move(original);
    expect_error(SQLITE_MISUSE, "moved", [&] { original.execute(1); });
    CHECK(find.execute<int, string>(1).at(0) == std::make_tuple(1, "a"));
    CHECK(find.execute<int, string>(unchecked, 2).at(0) == std::make_tuple(2, "b"));
    expect_error(SQLITE_MISMATCH, "got 2", [&] { find.execute<int>(unchecked, 9); });
    expect_error(SQLITE_MISMATCH, "column 2", [&] { find.execute<int, int>(1); });
    expect_error(SQLITE_RANGE, "got 0", [&] { find.execute<int, string>(unchecked); });

    int calls = 0;
    find.for_each<int, string_view>(
        unchecked,
        [&](int id, string_view name) {
            ++calls;
            expect_error(SQLITE_MISUSE, "already running", [&] { find.execute(2); });
            expect_error(SQLITE_MISUSE, "already running", [&] { Statement moved(std::move(find)); });
            CHECK(scalar<int>(db, "SELECT ?", id) == 2);
            CHECK(name == "b");
        },
        2);
    CHECK(calls == 1);

    auto echo = db.prepare("SELECT ?, ?");
    struct Cancelled {};
    try {
        echo.for_each<string_view, int>([](string_view, int) { throw Cancelled{}; }, string(8192, 'x'),
                                        1);
        CHECK(false);
    } catch (const Cancelled&) {
    }
    expect_error(SQLITE_MISUSE, "parameter 2", [&] {
        echo.execute(string(8192, 'x'), BlobView{nullptr, 1});
    });
    CHECK(echo.execute<int, int>(7, 9).at(0) == std::make_tuple(7, 9));

    db.execute("ALTER TABLE items ADD COLUMN qty INTEGER DEFAULT 5");
    expect_error(SQLITE_MISMATCH, "got 3", [&] { find.execute<int, string>(9); });
    CHECK(find.execute<int, string, int>(1).at(0) == std::make_tuple(1, "a", 5));
    if (sqlite3_libversion_number() >= 3035000) {
        auto write = db.prepare("UPDATE items SET qty=qty+1 WHERE id=? RETURNING *");
        db.execute("ALTER TABLE items ADD COLUMN note TEXT DEFAULT 'ok'");
        expect_error(SQLITE_MISMATCH, "got 4", [&] { write.execute<int, string, int>(unchecked, 1); });
        CHECK(write.execute<int, string, int, string>(1).at(0) == std::make_tuple(1, "a", 6, "ok"));
    }
}

void unchecked_reads() {
    Connection db;
    const string text("a\0b", 3);
    const Blob blob{0, 127, 255};
    CHECK(db.execute<int, double, string, Blob>(unchecked, "SELECT 3, 4.5, ?, ?", text, blob).at(0) ==
          std::make_tuple(3, 4.5, text, blob));
    CHECK(db.execute<optional<string>, optional<Blob>>(unchecked, "SELECT '', x''").at(0) ==
          std::make_tuple(optional<string>(""), optional<Blob>(Blob{})));
    const auto sql = "SELECT 1, NULL UNION ALL SELECT NULL, 2";
    CHECK(db.execute<optional<int>, optional<int>>(unchecked, sql) ==
          db.execute<optional<int>, optional<int>>(sql));
    CHECK(db.execute<int>(unchecked, "SELECT ?; SELECT ?", 1, 2).at(1) == std::make_tuple(2));
    int seen = 0;
    db.for_each<string_view, BlobView>(
        unchecked, "SELECT ?, ?",
        [&](string_view s, BlobView b) {
            CHECK(s == text && b.size == blob.size());
            CHECK(static_cast<const std::uint8_t*>(b.data)[2] == 255);
            ++seen;
        },
        text, blob);
    CHECK(seen == 1);
    // Checked optional reads still validate non-NULL values after an unchecked call.
    expect_error(SQLITE_MISMATCH, "got TEXT", [&] { db.execute<optional<int>>("SELECT '42'"); });
    expect_error(SQLITE_RANGE, "out of range",
                 [&] { db.execute<optional<std::uint8_t>>("SELECT 256"); });
    expect_error(SQLITE_RANGE, "parameter 1", [&] {
        db.execute<int>(unchecked, "SELECT ?", std::numeric_limits<std::uint64_t>::max());
    });
    expect_error(SQLITE_ERROR, "integer overflow", [&] {
        db.execute<int>(unchecked, "SELECT 1 UNION ALL SELECT abs(-9223372036854775808)");
    });
    db.execute("CREATE TABLE log(id INTEGER PRIMARY KEY)");
    CHECK(db.execute_transaction<int>(unchecked, "INSERT INTO log VALUES(1); SELECT id FROM log")
              .size() == 1);
    expect_error(SQLITE_MISMATCH, "got 2", [&] {
        db.execute_transaction<int>(unchecked, "INSERT INTO log VALUES(2); SELECT 1, 2");
    });
    CHECK(scalar<int>(db, "SELECT count(*) FROM log") == 1);
    auto scan = db.prepare("SELECT id FROM log");
    auto tx = db.transaction();
    auto error = expect_error(SQLITE_ABORT, "rollback()", [&] {
        scan.for_each<int>(unchecked, [&](int id) {
            expect_error(SQLITE_CONSTRAINT, "step",
                         [&] { db.execute("INSERT OR ROLLBACK INTO log VALUES(?)", id); });
        });
    });
    CHECK(error.extended_code() == SQLITE_ABORT_ROLLBACK);
    expect_error(SQLITE_ABORT, "rollback()", [&] { scan.execute(); });
    expect_error(SQLITE_ABORT, "rollback()", [&] { (void)db.prepare("SELECT 1"); });
    tx.rollback();
    CHECK(scan.execute<int>().size() == 1);
}

void run() {
    reuse();
    unchecked_reads();
}

} // namespace test
