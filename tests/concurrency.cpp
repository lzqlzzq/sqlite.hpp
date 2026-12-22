#include "support.hpp"

#include <atomic>
#include <thread>

namespace test {

void run() {
    Connection db;
    db.execute("CREATE TABLE log(n)");
    std::vector<std::thread> writers;
    std::atomic<int> failures{0};
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&, i] {
            try {
                for (int j = 0; j < 40; ++j) {
                    db.execute_transaction("INSERT INTO log VALUES(?)", i);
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

} // namespace test
