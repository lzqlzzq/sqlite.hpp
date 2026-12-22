#include "support.hpp"

#include <atomic>
#include <thread>

namespace test {

void shared_connection(int flags) {
    Connection db(":memory:", SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | flags);
    db.execute("CREATE TABLE log(n)");
    auto insert = db.prepare("INSERT INTO log VALUES(?)");
    std::vector<std::thread> writers;
    std::atomic<int> failures{0};
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&, i] {
            try {
                for (int j = 0; j < 40; ++j) {
                    if (j % 2 == 0)
                        db.execute_transaction("INSERT INTO log VALUES(?)", i);
                    else
                        insert.execute(i);
                    auto lookup = db.prepare("SELECT n FROM log WHERE n=? LIMIT 1");
                    if (lookup.execute<int>(sqlite::unchecked, i).at(0) != std::make_tuple(i))
                        ++failures;
                }
            } catch (...) {
                ++failures;
            }
        });
    }
    for (auto& writer : writers)
        writer.join();
    CHECK(failures == 0);
    CHECK(scalar<int>(db, "SELECT count(*) FROM log") == 160);
}

void run() {
    expect_error(SQLITE_MISUSE, "NOMUTEX", [] {
        Connection db(":memory:", SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOMUTEX);
    });
    shared_connection(0);
    shared_connection(SQLITE_OPEN_NOMUTEX);
}

} // namespace test
