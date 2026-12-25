#include "storage/wal.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "raft/random.h"
#include "raft_helpers.h"
#include "sim/disk.h"

namespace storage {

using raft::HardState;
using raft::LogChange;
using raft::LogEntry;
using raft::test::entry;

struct WalTest : testing::Test {
    // Tests run at the same time in separate processes, so each needs its own folder.
    std::filesystem::path folder =
        std::filesystem::temp_directory_path() /
        ("raft_wal_" + std::string(testing::UnitTest::GetInstance()->current_test_info()->name()));
    std::filesystem::path path = folder / "wal";

    WalTest() {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directory(folder);
    }
    ~WalTest() override { std::filesystem::remove_all(folder); }

    std::string read() const {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    void write(const std::string& bytes) const {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
    }
};

TEST_F(WalTest, StartsEmptyAndRemembers) {
    {
        Wal wal(path);
        EXPECT_EQ(wal.recovered_state(), HardState{});
        EXPECT_TRUE(wal.recovered_log().empty());
        wal.save(HardState{1, 2}, std::nullopt);
        wal.save(std::nullopt, LogChange{1, {entry(1, 1, "a"), entry(1, 2, "b")}});
        wal.save(HardState{2, std::nullopt}, LogChange{2, {entry(2, 2, std::string("\0\n", 2))}});
    }
    const Wal wal(path);
    EXPECT_EQ(wal.recovered_state(), (HardState{2, std::nullopt}));
    EXPECT_EQ(wal.recovered_log(),
              (std::vector<LogEntry>{entry(1, 1, "a"), entry(2, 2, std::string("\0\n", 2))}));
}

// A crash can stop a write at any byte. Whatever is left, the earlier records must
// survive and the log must keep working.
TEST_F(WalTest, DiscardsAHalfWrittenLastRecord) {
    {
        Wal wal(path);
        wal.save(HardState{1, 1}, LogChange{1, {entry(1, 1, "safe")}});
    }
    const std::string first = read();
    {
        Wal wal(path);
        wal.save(HardState{2, 2}, LogChange{2, {entry(2, 2, "lost")}});
    }
    const std::string both = read();
    ASSERT_GT(both.size(), first.size());
    for (std::size_t size = first.size(); size < both.size(); ++size) {
        write(both.substr(0, size));
        {
            Wal wal(path);
            ASSERT_EQ(wal.recovered_state(), (HardState{1, 1})) << size;
            ASSERT_EQ(wal.recovered_log().size(), 1U) << size;
            ASSERT_EQ(read(), first) << size;
            wal.save(HardState{3, 3}, std::nullopt);
        }
        ASSERT_EQ(Wal(path).recovered_state(), (HardState{3, 3})) << size;
    }
}

TEST_F(WalTest, DiscardsADamagedLastRecordButRefusesEarlierDamage) {
    {
        Wal wal(path);
        wal.save(HardState{1, 1}, std::nullopt);
    }
    const std::size_t first_size = read().size();
    {
        Wal wal(path);
        wal.save(HardState{2, 2}, std::nullopt);
    }
    const std::string good = read();
    for (std::size_t i = 4; i < good.size(); ++i) {
        const bool in_length = i >= first_size && i < first_size + 4;
        if (in_length) {
            continue;  // Covered by the truncation test.
        }
        std::string bad = good;
        bad[i] = static_cast<char>(bad[i] ^ 0x40);
        write(bad);
        if (i < first_size) {
            EXPECT_THROW(Wal{path}, std::runtime_error) << i;
            EXPECT_EQ(read(), bad) << "a damaged file must be left alone for inspection";
        } else {
            EXPECT_EQ(Wal(path).recovered_state(), (HardState{1, 1})) << i;
        }
    }
}

// The simulator's results only carry over if its fake disk behaves like the real one.
TEST_F(WalTest, AgreesWithTheSimulatedDisk) {
    raft::Random random(1);
    sim::Disk disk;
    for (int restart = 0; restart < 20; ++restart) {
        Wal wal(path);
        ASSERT_EQ(wal.recovered_state(), disk.state());
        ASSERT_EQ(wal.recovered_log(), disk.log());
        for (int i = 0; i < 10; ++i) {
            std::optional<HardState> state;
            std::optional<LogChange> change;
            if (random.between(0, 1) == 0) {
                state = HardState{random.next(), std::nullopt};
            }
            if (random.between(0, 2) > 0) {
                const raft::Index from = random.between(1, disk.log().size() + 1);
                const raft::Index count = random.between(0, 3);
                change = LogChange{from, {}};
                for (raft::Index n = 0; n < count; ++n) {
                    change->entries.push_back(entry(random.next(), from + n, "v"));
                }
            }
            wal.save(state, change);
            disk.write(state, change);
            disk.sync();
        }
    }
}

}  // namespace storage
