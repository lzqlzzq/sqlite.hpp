#include <sqlite.hpp>

int main() {
    sqlite::Connection db;
    auto query = db.prepare("SELECT 'text'");
    (void)query.execute<std::optional<std::string_view>>(sqlite::unchecked);
}
