#include "support.hpp"

namespace test {

void run() {
    Connection db;
    const string text("a\0b", 3);
    const Blob blob{0, 127, 255};
    CHECK(scalar<string>(db, "SELECT ?", text) == text);
    CHECK(scalar<string>(db, "SELECT ?", string_view(text)) == text);
    CHECK(scalar<string>(db, "SELECT ?", string(1024, 'a')) == string(1024, 'a'));
    const char raw[3] = {'a', 'b', 'c'};
    CHECK(scalar<string>(db, "SELECT ?", raw) == "abc");
    CHECK(scalar<Blob>(db, "SELECT ?", blob) == blob);
    CHECK(scalar<Blob>(db, "SELECT ?", BlobView{blob.data(), blob.size()}) == blob);
    CHECK(scalar<string>(db, "SELECT ?", BlobView{text.data(), text.size()}) == text);
    CHECK(scalar<string>(db, "SELECT ?", Blob{}).empty());
    CHECK(scalar<string>(db, "SELECT typeof(?)", string_view{}) == "text");
    CHECK(scalar<string>(db, "SELECT typeof(?)", BlobView{}) == "blob");
    const string_view view(text);
    CHECK(
        db.execute<string, string>("SELECT typeof(?), typeof(?)", view, sqlite::as_blob(view)).at(0) ==
        std::make_tuple("text", "blob"));
    CHECK(scalar<string>(db, "SELECT hex(?)", sqlite::as_blob(view)) == "610062");
    CHECK(scalar<string>(db, "SELECT typeof(?)", sqlite::as_blob({})) == "blob");
    CHECK(scalar<Blob>(db, "SELECT ?", sqlite::as_blob({})).empty());
    CHECK(scalar<Blob>(db, "SELECT ?", sqlite::as_blob(string_view("\0\x7f\xff", 3))) == blob);
    CHECK(scalar<Blob>(db, "SELECT ?", Blob{}).empty());
    CHECK(scalar<string>(db, "SELECT ?", string_view{}).empty());
    CHECK(scalar<optional<string>>(db, "SELECT ?", optional<string>("hello")) == "hello");
    CHECK(scalar<Blob>(db, "SELECT ?", optional<Blob>(blob)) == blob);
    CHECK(scalar<string>(db, "SELECT ?", optional<string_view>(view)) == text);
    CHECK(scalar<string>(db, "SELECT typeof(?)", optional<BlobView>(sqlite::as_blob(view))) == "blob");
    CHECK(!scalar<optional<int>>(db, "SELECT ?", optional<int>{}));
    CHECK(!scalar<optional<string>>(db, "SELECT ?", static_cast<const char*>(nullptr)));
    CHECK(!scalar<optional<Blob>>(db, "SELECT ?", nullptr));
    CHECK(!scalar<optional<double>>(db, "SELECT ?", std::nullopt));
    CHECK(scalar<bool>(db, "SELECT ?", true));
    CHECK(!scalar<bool>(db, "SELECT 0"));
    CHECK(scalar<std::int8_t>(db, "SELECT -128") == -128);
    CHECK(scalar<std::uint8_t>(db, "SELECT 255") == 255);
    expect_error(SQLITE_RANGE, "out of range", [&] { db.execute<bool>("SELECT 2"); });
    expect_error(SQLITE_RANGE, "out of range", [&] { db.execute<std::int8_t>("SELECT 128"); });
    expect_error(SQLITE_RANGE, "out of range", [&] { db.execute<std::uint8_t>("SELECT 256"); });
    CHECK(scalar<string>(db, "SELECT ?", "café ☕") == "café ☕");
    CHECK(scalar<double>(db, "SELECT ? + ?", 3, 0.5f) == 3.5);
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    CHECK(scalar<std::uint64_t>(db, "SELECT ?", max) == static_cast<std::uint64_t>(max));
    CHECK(scalar<long long>(db, "SELECT ?", -max - 1) == -max - 1);

    expect_error(SQLITE_MISUSE, "parameter 1", [&] { db.execute("SELECT ?", BlobView{nullptr, 1}); });
    expect_error(SQLITE_RANGE, "parameter 2",
                 [&] { db.execute("SELECT ?, ?", text, std::numeric_limits<std::uint64_t>::max()); });
    expect_error(SQLITE_RANGE, "column 1", [&] { db.execute<unsigned>("SELECT -1"); });
    expect_error(SQLITE_RANGE, "column 1", [&] { db.execute<int>("SELECT 4294967296"); });
    expect_error(SQLITE_MISMATCH, "std::optional", [&] { db.execute<string>("SELECT NULL"); });
    expect_error(SQLITE_MISMATCH, "column 2 (age)",
                 [&] { db.execute<int, int>("SELECT 1, 'unknown' AS age"); });
    expect_error(SQLITE_MISMATCH, "column 1", [&] { db.execute<int, int>("SELECT NULL, NULL"); });
}

} // namespace test
