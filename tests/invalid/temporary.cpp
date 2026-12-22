#include <sqlite.hpp>

struct Label {
    operator std::string() const { return "temporary"; }
};

int main() {
    sqlite::Connection db;
    // A conversion inside bind() would destroy the text before SQLite steps the statement.
    db.execute("SELECT ?", Label{});
}
