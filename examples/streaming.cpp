#include <sqlite.hpp>

#include <array>
#include <iostream>
#include <optional>
#include <string_view>
#include <tuple>

int main() {
    try {
        using Row = std::tuple<std::string_view, std::optional<sqlite::Blob>>;
        const std::array<Row, 3> files{{
            {"icon", sqlite::Blob{0x00, 0xff, 0x10}},
            {"empty", sqlite::Blob{}},
            {"pending", std::nullopt},
        }};

        sqlite::Connection db;
        db.execute("CREATE TABLE files(name TEXT PRIMARY KEY, content BLOB)");
        db.executemany("INSERT INTO files VALUES(?, ?)", files);

        // Consume both views during this callback. Copy a value if it must outlive the row.
        std::size_t total_bytes = 0;
        db.for_each<std::string_view, std::optional<std::string_view>>(
            "SELECT name, content FROM files WHERE name LIKE ? ORDER BY name",
            [&](std::string_view name, std::optional<std::string_view> content) {
                std::cout << name << " ";
                if (content) {
                    total_bytes += content->size();
                    std::cout << content->size() << " bytes\n";
                } else {
                    std::cout << "missing\n";
                }
            },
            "%");
        std::cout << "Total " << total_bytes << " bytes\n";
    } catch (const sqlite::SqliteError& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
