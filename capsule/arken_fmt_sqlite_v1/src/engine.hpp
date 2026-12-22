#pragma once
#include "arken_fmt_sqlite_v1/sqlite.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sqlite3.h>
#include <utility>

// The sandboxed engine: one database image, opened in memory, for the life of one conversion.
namespace arken::fmt::sqlite::engine {
struct Close { void operator()(sqlite3* db) const noexcept { sqlite3_close_v2(db); } };
struct Finalize { void operator()(sqlite3_stmt* statement) const noexcept { sqlite3_finalize(statement); } };
using Connection = std::unique_ptr<sqlite3, Close>;
using Statement = std::unique_ptr<sqlite3_stmt, Finalize>;

struct Name {
    std::string raw;        // exactly as stored (UTF-8 as the engine reports it)
    enum class Kind { table, internal, view, virtualTable } kind = Kind::table;
    bool shadow = false;    // belongs to a virtual table
    std::uint64_t columns = 0; // tables only
    bool computed = false;  // has a VIRTUAL generated column: reading it evaluates an expression
    bool clustered = false; // WITHOUT ROWID
    std::string scan;       // clause that forces the scan of the table itself; empty for a view
};

class Session {
public:
    explicit Session(const Limits& limits) : limits_(limits) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session();
    [[nodiscard]] Error open(std::span<const std::byte> source, Summary& summary);
    [[nodiscard]] const std::vector<Name>& names() const noexcept { return names_; }
    [[nodiscard]] Error count(const Name& name, std::uint64_t& rows);
    // Prepares SELECT * on the named table or view. rows: how many a table holds.
    [[nodiscard]] Error select(const Name& name, std::uint64_t rows, Statement& statement);
    // Lets views and tables with generated columns hold values up to 32 times longer, with 32 times fewer steps.
    void allowLongValues() noexcept { longValues_ = true; }
    // done is true at the end of the rows.
    [[nodiscard]] Error step(sqlite3_stmt* statement, bool& done);
    [[nodiscard]] Error classify(int code) const noexcept;
    [[nodiscard]] sqlite3* handle() const noexcept { return db_.get(); }

private:
    struct Gate { Session* session; std::string name; bool refused; bool quadratic; };
    static int Progress(void*) noexcept;
    static int Authorize(void*, int, const char*, const char*, const char*, const char*) noexcept;
    static void Metered(sqlite3_context*, int, sqlite3_value**) noexcept;
    // Bounds the statements that evaluate expressions stored in the file (views, generated columns).
    void restrict(bool restricted, std::uint64_t bytes);
    [[nodiscard]] Error prepare(const std::string& sql, Statement& statement);
    static void NeedCollation(void*, sqlite3*, int, const char*) noexcept;
    static int UnknownOrder(void*, int, const void*, int, const void*) noexcept;
    [[nodiscard]] Error installFunctions();
    [[nodiscard]] Error check(Summary& summary);
    [[nodiscard]] Error readSchema(std::uint32_t pageSize);

    std::unique_lock<std::mutex> lock_;
    const Limits& limits_;
    std::vector<unsigned char> image_;
    std::vector<std::unique_ptr<Gate>> gates_;
    Connection db_, helper_;                     // closed before image_ and gates_ go away
    std::map<std::pair<std::string, int>, Statement> calls_;
    std::vector<Name> names_;
    std::set<std::string> readable_;
    std::uint32_t pageSize_ = 0;
    std::uint64_t steps_ = 0, viewSteps_ = 0, viewAllowance_ = 0, work_ = 0;
    bool restricted_ = false, longValues_ = false, stepsExceeded_ = false, refusedFunction_ = false, refusedRead_ = false, unknownOrder_ = false;
};
}
