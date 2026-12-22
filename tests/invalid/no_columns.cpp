#include <sqlite_cpp/database.hpp>

int main() {
    sqlite::Connection db;
    db.for_each("SELECT 1", [](int) {});
}
