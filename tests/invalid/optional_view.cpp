#include <sqlite_cpp/database.hpp>

int main() {
    sqlite::Connection db;
    db.execute<std::optional<sqlite::BlobView>>("SELECT NULL");
}
