#include <sqlite_cpp/database.hpp>

int read_value(sqlite::Connection& db) {
    auto rows = db.execute<int>("SELECT value FROM test");
    return std::get<0>(rows.at(0));
}
