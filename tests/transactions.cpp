#include "support.hpp"

namespace test {

namespace {
struct BatchRange {
    std::vector<std::pair<int, string>> rows;

    auto begin() { return rows.begin(); }
    auto end() { return rows.end(); }
};

// Only the free functions support const iteration. Range-for would pick the mutable members.
auto begin(const BatchRange& batch) {
    return batch.rows.begin();
}
auto end(const BatchRange& batch) {
    return batch.rows.end();
}
} // namespace

void batch_ranges() {
    Connection db;
    db.execute("CREATE TABLE t(id INTEGER, name TEXT)");
    const auto insert = "INSERT INTO t VALUES(?, ?)";
    db.executemany(insert, BatchRange{{{1, "one"}, {2, "two"}}});
    db.executemany(insert, BatchRange{});
    CHECK(scalar<string>(db, "SELECT name FROM t WHERE id=2") == "two");
    CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 2);
    expect_error(SQLITE_RANGE, "expected 1 parameter(s), got 2",
                 [&] { db.executemany("SELECT ?", BatchRange{}); });
}

void batch_and_transactions() {
    Connection db;
    db.execute("CREATE TABLE t(value TEXT UNIQUE)");
    const string insert = "INSERT INTO t VALUES(?)";
    using Batch = std::vector<std::tuple<string>>;
    const Batch data{{"one"}, {"two"}};
    db.executemany(insert + "; /* tail */", data);
    db.executemany(insert, Batch{});
    auto count = [&] { return scalar<int>(db, "SELECT count(*) FROM t"); };
    CHECK(count() == 2);

    auto error = expect_error(SQLITE_CONSTRAINT, "batch row 2", [&] {
        db.executemany(insert, Batch{{"sensitive"}, {"sensitive"}});
    });
    CHECK(error.extended_code() == SQLITE_CONSTRAINT_UNIQUE);
    CHECK(string_view(error.what()).find("sensitive") == string_view::npos);
    CHECK(count() == 2);
    expect_error(SQLITE_RANGE, "got 1", [&] { db.executemany("SELECT ?, ?", Batch{}); });
    expect_error(SQLITE_MISUSE, "one SQL statement",
                 [&] { db.executemany(insert + "; SELECT 1", data); });
    expect_error(SQLITE_CONSTRAINT, "statement 2",
                 [&] { db.execute_transaction(insert + ";" + insert, "three", "one"); });
    CHECK(count() == 2);
    {
        auto tx = db.transaction();
        db.execute(insert, "three");
        expect_error(SQLITE_MISUSE, "already active", [&] { auto nested = db.transaction(); });
    }
    CHECK(count() == 2);
    {
        auto tx = db.transaction();
        db.execute(insert, "three");
        tx.commit();
        expect_error(SQLITE_MISUSE, "already finished", [&] { tx.rollback(); });
    }
    CHECK(count() == 3);
    {
        auto tx = db.transaction();
        db.execute(insert, "four");
        tx.rollback();
    }
    CHECK(count() == 3);
    {
        auto legacy = db.getTranscationGuard();
        db.execute(insert, "four");
    }
    CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 4);
    CHECK(std::get<0>(db.execute_transcation<int>("SELECT ?", std::make_tuple(3)).at(0)) == 3);
    expect_error(SQLITE_CONSTRAINT, "UNIQUE", [&] {
        auto legacy = db.getTranscationGuard();
        db.execute(insert, "five");
        db.execute(insert, "one");
    });
    CHECK(count() == 4);

    db.execute("PRAGMA foreign_keys=ON; CREATE TABLE p(id INTEGER PRIMARY KEY);"
               "CREATE TABLE c(id REFERENCES p(id) DEFERRABLE INITIALLY DEFERRED)");
    auto commit = expect_error(SQLITE_CONSTRAINT, "COMMIT",
                               [&] { db.execute_transaction("INSERT INTO c VALUES(1)"); });
    CHECK(commit.extended_code() == SQLITE_CONSTRAINT_FOREIGNKEY);
    expect_error(SQLITE_CONSTRAINT, "COMMIT", [&] {
        auto legacy = db.getTranscationGuard();
        db.execute("INSERT INTO c VALUES(1)");
    });
    CHECK(scalar<int>(db, "SELECT count(*) FROM c") == 0);
    {
        auto tx = db.transaction();
        db.execute("INSERT INTO c VALUES(2)");
        expect_error(SQLITE_CONSTRAINT, "COMMIT", [&] { tx.commit(); });
        // Repair the deferred constraint while the guard still owns the transaction.
        db.execute("INSERT INTO p VALUES(2)");
        tx.commit();
    }
    db.execute_transaction("INSERT INTO p VALUES(1); INSERT INTO c VALUES(1)");
    CHECK(scalar<int>(db, "SELECT count(*) FROM c") == 2);
}

void rollback_on_callback_failure() {
    Connection db;
    db.execute("CREATE TABLE t(n INTEGER)");
    struct Cancelled {};
    try {
        auto tx = db.transaction();
        db.execute("INSERT INTO t VALUES(7)");
        db.for_each<int>("SELECT n FROM t", [](int) { throw Cancelled{}; });
        tx.commit();
        CHECK(false);
    } catch (const Cancelled&) {
        CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 0);
    }
}

void nested_operations() {
    Connection db;
    db.execute("CREATE TABLE items(id INTEGER PRIMARY KEY, value TEXT)");
    auto count = [&] { return scalar<int>(db, "SELECT count(*) FROM items"); };
    const auto insert = "INSERT INTO items VALUES(?, ?)";
    const std::array<std::pair<int, string>, 2> pairs{{{1, "one"}, {2, "two"}}};
    const std::vector<std::array<int, 2>> duplicate{{3, 3}, {1, 1}};
    {
        auto tx = db.transaction();
        db.executemany(insert, pairs);
        expect_error(SQLITE_CONSTRAINT, "batch row 2", [&] { db.executemany(insert, duplicate); });
        CHECK(count() == 2);
        db.execute_transaction(insert, 3, "three");
        CHECK(count() == 3);
        tx.rollback();
    }
    CHECK(count() == 0);
    db.executemany<int, string>(insert, {{1, "one"}, {2, "two"}});
    CHECK(count() == 2);
}

void automatic_rollback() {
    Connection db;
    db.execute("CREATE TABLE t(id INTEGER PRIMARY KEY); INSERT INTO t VALUES(1)");
    const auto insert = "INSERT INTO t VALUES(?)";
    const auto conflict = "INSERT OR ROLLBACK INTO t VALUES(?)";
    {
        auto tx = db.transaction();
        db.execute(insert, 2);
        expect_error(SQLITE_CONSTRAINT, "step", [&] { db.execute(conflict, 1); });

        // SQLite is back in autocommit. A stray write here would survive tx.rollback().
        auto error = expect_error(SQLITE_ABORT, "rollback()", [&] { db.execute(insert, 3); });
        CHECK(error.extended_code() == SQLITE_ABORT_ROLLBACK);
        expect_error(SQLITE_ABORT, "rollback()", [&] { db.execute<int>("SELECT 1"); });
        expect_error(SQLITE_ABORT, "rollback()", [&] { db.execute_transaction(insert, 4); });
        expect_error(SQLITE_ABORT, "rollback()", [&] { db.executemany<int>(insert, {{5}}); });
        expect_error(SQLITE_ABORT, "rollback()", [&] { auto nested = db.transaction(); });
        expect_error(SQLITE_ABORT, "rollback()", [&] { tx.commit(); });
        tx.rollback();
        expect_error(SQLITE_MISUSE, "already finished", [&] { tx.commit(); });
        CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 1);
    }
    {
        auto tx = db.transaction();
        db.execute(insert, 2);
        // OR ROLLBACK also removes the outer transaction behind a batch savepoint.
        expect_error(SQLITE_CONSTRAINT, "batch row 2", [&] {
            db.executemany<int>(conflict, {{3}, {1}});
        });
        expect_error(SQLITE_ABORT, "rollback()", [&] { db.execute(insert, 4); });
    }
    CHECK(scalar<int>(db, "SELECT count(*) FROM t") == 1);
    for (auto query : {"SELECT 1", "SELECT 1 UNION ALL SELECT 2; INSERT INTO t VALUES(3)"}) {
        auto tx = db.transaction();
        // Stop immediately, even if the callback catches the conflict on the last row.
        int calls = 0;
        auto error = expect_error(SQLITE_ABORT, "rollback()", [&] {
            db.for_each<int>(query, [&](int id) {
                if (++calls == 1) {
                    expect_error(SQLITE_CONSTRAINT, "step",
                                 [&] { db.execute_transaction(conflict, id); });
                }
            });
        });
        CHECK(calls == 1);
        CHECK(error.extended_code() == SQLITE_ABORT_ROLLBACK);
    }
    db.execute_transaction(insert, 2);
    CHECK(scalar<int>(db, "SELECT sum(id) FROM t") == 3);
}

void run() {
    batch_ranges();
    batch_and_transactions();
    nested_operations();
    automatic_rollback();
    rollback_on_callback_failure();
}

} // namespace test
