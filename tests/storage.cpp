#include "support.hpp"

#include <filesystem>
#include <random>

namespace test {
namespace fs = std::filesystem;

namespace {
struct TemporaryDirectory {
    fs::path path =
        fs::temp_directory_path() / ("sqlite.hpp-" + std::to_string(std::random_device{}()));

    TemporaryDirectory() { CHECK(fs::create_directory(path)); }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void persistence(const string& path) {
    expect_error(SQLITE_CANTOPEN, "open database",
                 [&] { Connection missing(path, SQLITE_OPEN_READONLY); });
    {
        Connection writer(path);
        writer.execute_transaction("CREATE TABLE data(id INTEGER PRIMARY KEY, body BLOB);"
                                   "INSERT INTO data VALUES(?, ?)",
                                   1, Blob{1, 0, 255});
        auto tx = writer.transaction();
        writer.execute("DELETE FROM data");
    }

    Connection reader(path, SQLITE_OPEN_READONLY);
    CHECK(scalar<Blob>(reader, "SELECT body FROM data") == Blob({1, 0, 255}));
    expect_error(SQLITE_READONLY, "DELETE FROM data", [&] { reader.execute("DELETE FROM data"); });
    CHECK(scalar<string>(reader, "PRAGMA integrity_check") == "ok");
}

void lock_recovery(const string& path) {
    Connection writer(path);
    Connection reader(path);
    // A rollback journal makes a reader block COMMIT, even if WAL is the build default.
    CHECK(scalar<string>(writer, "PRAGMA journal_mode=DELETE") == "delete");
    writer.execute("PRAGMA busy_timeout=0");
    reader.execute("PRAGMA busy_timeout=0");
    {
        auto tx = writer.transaction();
        expect_error(SQLITE_BUSY, "BEGIN IMMEDIATE", [&] { auto blocked = reader.transaction(); });
        tx.rollback();
    }

    reader.execute("BEGIN");
    CHECK(scalar<int>(reader, "SELECT count(*) FROM data") == 1);
    auto tx = writer.transaction();
    writer.execute("INSERT INTO data VALUES(2, NULL)");
    expect_error(SQLITE_BUSY, "COMMIT", [&] { tx.commit(); });
    CHECK(scalar<int>(reader, "SELECT count(*) FROM data") == 1);
    reader.execute("ROLLBACK");

    // Retry the commit itself. Replaying the INSERT would duplicate a write.
    tx.commit();
    CHECK(scalar<int>(reader, "SELECT count(*) FROM data") == 2);
}
} // namespace

void run() {
    const TemporaryDirectory directory;
    const auto file = (directory.path / "test.sqlite").string();
    persistence(file);
    lock_recovery(file);
}

} // namespace test
