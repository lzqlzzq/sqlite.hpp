#include <sqlite.hpp>

int main() {
    sqlite::Connection db;
    db.for_each("SELECT 1", [](int) {});
}
