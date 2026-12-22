#include "support.hpp"

#include <cstring>
#include <memory>

namespace test {

void run() {
    Connection db;
    int seen = 0;
    db.for_each<optional<string_view>, optional<BlobView>>(
        "SELECT ?, ? UNION ALL SELECT NULL, NULL",
        [&](auto text, auto blob) {
            if (++seen == 1)
                CHECK(text && text->empty() && blob && blob->size == 0);
            else
                CHECK(!text && !blob);
        },
        string_view{}, Blob{});
    CHECK(seen == 2);

    const string text(4096, 'X');
    const Blob bytes{0, 5, 7, 0};
    const auto sql = "SELECT ?1, ?2 UNION ALL SELECT ?1, ?2";
    seen = 0;
    db.for_each<string_view, BlobView>(
        sql,
        [&](string_view s, BlobView b) {
            auto nested = db.execute<string, Blob>(sql, "inner", Blob{1});
            CHECK(nested.size() == 2 && std::get<0>(nested[0]) == "inner");
            CHECK(s == text && b.size == bytes.size());
            CHECK(std::memcmp(b.data, bytes.data(), b.size) == 0);
            ++seen;
        },
        text, bytes);
    CHECK(seen == 2);

    struct Stop {};
    try {
        db.for_each<string_view>(
            "SELECT ?", [](string_view) { throw Stop{}; }, string(8192, 'x'));
        CHECK(false);
    } catch (const Stop&) {
    }
    CHECK(scalar<string>(db, "SELECT ?", "reused") == "reused");

    // Evict every idle statement while a borrowed row is still in use.
    db.for_each<string_view>(
        "SELECT ?",
        [&](string_view outer) {
            for (int i = 0; i < 32; ++i) {
                CHECK(scalar<int>(db, "SELECT " + std::to_string(i)) == i);
            }
            CHECK(outer == text);
        },
        text);

    // Stateful, move-only callbacks need no std::function or heap copy.
    auto visit = [counter = std::make_unique<int>(0)](int value) mutable {
        CHECK(value == ++*counter);
    };
    db.for_each<int>("SELECT 1 UNION ALL SELECT 2", visit);
    db.for_each<int>("SELECT 3", visit);

    seen = 0;
    db.for_each<int>("SELECT 1 WHERE 0", [&](int) { ++seen; });
    CHECK(seen == 0);

    auto owned = Connection().execute<string, Blob>("SELECT ?, ?", text, bytes);
    CHECK(owned.at(0) == std::make_tuple(text, bytes));
}

} // namespace test
