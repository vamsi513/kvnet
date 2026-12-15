// Unit tests for the command executor. Plain asserts, no test framework.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../src/protocol.hpp"

static int failures = 0;

// The recency order as one comparable string, most recently used first.
static std::string order_of(const kvnet::Store& s) {
    std::string out;
    for (const auto& key : s.lru_order()) {
        if (!out.empty()) out += ",";
        out += key;
    }
    return out;
}

#define CHECK_EQ(actual, expected)                                              \
    do {                                                                        \
        std::string a_ = (actual), e_ = (expected);                             \
        if (a_ != e_) {                                                         \
            std::fprintf(stderr, "FAIL line %d: got [%s] want [%s]\n", __LINE__, \
                         a_.c_str(), e_.c_str());                               \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

int main() {
    kvnet::Store s;
    CHECK_EQ(s.execute("PING"), "+PONG\r\n");
    CHECK_EQ(s.execute("ping"), "+PONG\r\n");                    // case-insensitive
    CHECK_EQ(s.execute("SET a 1"), "+OK\r\n");
    CHECK_EQ(s.execute("GET a"), "$1\r\n");
    CHECK_EQ(s.execute("GET missing"), "*-1\r\n");
    CHECK_EQ(s.execute("SET neg -1"), "+OK\r\n");
    CHECK_EQ(s.execute("GET neg"), "$-1\r\n");                  // a hit, not a miss
    CHECK_EQ(s.execute("DEL neg"), ":1\r\n");
    CHECK_EQ(s.execute("GET neg"), "*-1\r\n");                  // now a miss
    CHECK_EQ(s.execute("SET greeting hello world"), "+OK\r\n");  // value keeps spaces
    CHECK_EQ(s.execute("GET greeting"), "$hello world\r\n");
    CHECK_EQ(s.execute("DEL a"), ":1\r\n");
    CHECK_EQ(s.execute("DEL a"), ":0\r\n");
    CHECK_EQ(s.execute("INCR n"), ":1\r\n");                     // missing key starts at 0
    CHECK_EQ(s.execute("INCR n"), ":2\r\n");
    CHECK_EQ(s.execute("SET word abc"), "+OK\r\n");
    CHECK_EQ(s.execute("INCR word"), "-ERR value is not an integer\r\n");
    CHECK_EQ(s.execute("SET n 12abc"), "+OK\r\n");
    CHECK_EQ(s.execute("INCR n"), "-ERR value is not an integer\r\n");
    CHECK_EQ(s.execute(""), "-ERR empty command\r\n");
    CHECK_EQ(s.execute("   "), "-ERR empty command\r\n");
    CHECK_EQ(s.execute("SET onlykey"), "-ERR usage: SET key value\r\n");
    CHECK_EQ(s.execute("GET"), "-ERR usage: GET key\r\n");
    CHECK_EQ(s.execute("NOPE x"), "-ERR unknown command\r\n");
    CHECK_EQ(s.execute("SET big 99999999999999999999"), "+OK\r\n");
    CHECK_EQ(s.execute("INCR big"), "-ERR value is not an integer\r\n");  // too long to parse
    CHECK_EQ(s.execute("SET max 9223372036854775807"), "+OK\r\n");
    CHECK_EQ(s.execute("INCR max"), "-ERR value out of range\r\n");       // would overflow
    CHECK_EQ(s.execute("GET max"), "$9223372036854775807\r\n");           // left unchanged

    // Recency order with no limit configured, so nothing is ever evicted.
    {
        kvnet::Store l;
        CHECK_EQ(order_of(l), "");
        l.execute("SET a 1");
        l.execute("SET b 2");
        l.execute("SET c 3");
        CHECK_EQ(order_of(l), "c,b,a");              // newest first
        CHECK_EQ(l.execute("GET a"), "$1\r\n");
        CHECK_EQ(order_of(l), "a,c,b");              // GET counts as use
        CHECK_EQ(l.execute("SET b 9"), "+OK\r\n");
        CHECK_EQ(order_of(l), "b,a,c");              // SET counts as use
        CHECK_EQ(l.execute("GET b"), "$9\r\n");      // updated in place
        CHECK_EQ(std::to_string(l.size()), "3");     // and added no key
        CHECK_EQ(l.execute("INCR c"), ":4\r\n");
        CHECK_EQ(order_of(l), "c,b,a");              // INCR counts as use
        CHECK_EQ(l.execute("GET missing"), "*-1\r\n");
        CHECK_EQ(order_of(l), "c,b,a");              // a miss changes nothing
        CHECK_EQ(l.execute("DEL b"), ":1\r\n");
        CHECK_EQ(order_of(l), "c,a");                // delete unlinks cleanly
        CHECK_EQ(l.execute("DEL b"), ":0\r\n");
        CHECK_EQ(order_of(l), "c,a");
        CHECK_EQ(l.execute("DEL c"), ":1\r\n");      // deleting the newest
        CHECK_EQ(order_of(l), "a");
        CHECK_EQ(l.execute("DEL a"), ":1\r\n");      // deleting the last one
        CHECK_EQ(order_of(l), "");
        CHECK_EQ(l.execute("SET z 1"), "+OK\r\n");   // list still usable after
        CHECK_EQ(order_of(l), "z");
        CHECK_EQ(l.execute("INFO"), "+keys=1 maxkeys=0 evicted=0\r\n");
    }

    // Eviction once the limit is reached.
    {
        kvnet::Store l(3);
        l.execute("SET a 1");
        l.execute("SET b 2");
        l.execute("SET c 3");
        CHECK_EQ(order_of(l), "c,b,a");
        CHECK_EQ(l.execute("INFO"), "+keys=3 maxkeys=3 evicted=0\r\n");
        CHECK_EQ(l.execute("GET a"), "$1\r\n");      // a is no longer the oldest
        CHECK_EQ(l.execute("SET d 4"), "+OK\r\n");   // so b is evicted
        CHECK_EQ(order_of(l), "d,a,c");
        CHECK_EQ(l.execute("GET b"), "*-1\r\n");
        CHECK_EQ(std::to_string(l.size()), "3");     // never exceeds the limit
        CHECK_EQ(l.execute("INFO"), "+keys=3 maxkeys=3 evicted=1\r\n");
        CHECK_EQ(l.execute("SET d 5"), "+OK\r\n");   // updating evicts nothing
        CHECK_EQ(order_of(l), "d,a,c");
        CHECK_EQ(l.execute("INFO"), "+keys=3 maxkeys=3 evicted=1\r\n");
        CHECK_EQ(l.execute("INCR e"), ":1\r\n");     // a new key from INCR evicts too
        CHECK_EQ(order_of(l), "e,d,a");
        CHECK_EQ(l.execute("GET c"), "*-1\r\n");
        CHECK_EQ(l.execute("INFO"), "+keys=3 maxkeys=3 evicted=2\r\n");
    }

    // A limit of one keeps only the most recently used key.
    {
        kvnet::Store l(1);
        CHECK_EQ(l.execute("SET a 1"), "+OK\r\n");
        CHECK_EQ(order_of(l), "a");
        CHECK_EQ(l.execute("SET b 2"), "+OK\r\n");
        CHECK_EQ(order_of(l), "b");
        CHECK_EQ(l.execute("GET a"), "*-1\r\n");
        CHECK_EQ(l.execute("GET b"), "$2\r\n");
        CHECK_EQ(l.execute("SET b 3"), "+OK\r\n");   // update in place, no eviction
        CHECK_EQ(order_of(l), "b");
        CHECK_EQ(l.execute("INFO"), "+keys=1 maxkeys=1 evicted=1\r\n");
        CHECK_EQ(l.execute("DEL b"), ":1\r\n");      // empty, then refill
        CHECK_EQ(order_of(l), "");
        CHECK_EQ(l.execute("SET c 4"), "+OK\r\n");
        CHECK_EQ(order_of(l), "c");
        CHECK_EQ(l.execute("INFO"), "+keys=1 maxkeys=1 evicted=1\r\n");
    }

    // INFO itself.
    {
        kvnet::Store l;
        CHECK_EQ(l.execute("info"), "+keys=0 maxkeys=0 evicted=0\r\n");  // case-insensitive
        CHECK_EQ(l.execute("INFO extra"), "-ERR usage: INFO\r\n");
    }

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::puts("all protocol tests passed");
    return 0;
}
