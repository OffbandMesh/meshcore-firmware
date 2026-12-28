// #2665: TableStorage, the fixed-capacity tables that move to PSRAM on boards
// that have it. Both forms are tested here directly (the third template
// argument), so the heap form is exercised on the host even though the native
// env's default is the member array.

#include <gtest/gtest.h>

#include <helpers/TableStorage.h>

#include <stdint.h>
#include <string.h>

using offband::TablePlace;
using offband::TableRecord;
using offband::TableStorage;

namespace {

// Has a user-provided constructor, like mesh::Identity inside ContactInfo.
struct Marked {
  uint32_t mark;
  uint8_t pad[12];
  Marked() : mark(0xC0FFEEu) {}
};

// A plain aggregate, like MyMesh::Frame: default-init leaves it as the memory was.
struct Plain {
  uint8_t len;
  uint8_t buf[31];
};

int recordCount() {
  const TableRecord* r = nullptr;
  return offband::tableRecords(&r);
}

const TableRecord& lastRecord() {
  const TableRecord* r = nullptr;
  const int n = offband::tableRecords(&r);
  return r[n - 1];
}

}  // namespace

// ---- positive ----

TEST(TableStorage, StaticFormIsAMemberArray) {
  const int before = recordCount();
  TableStorage<Plain, 16, false> t("static_plain");
  EXPECT_EQ(sizeof(t), sizeof(Plain) * 16);   // no pointer, no bookkeeping
  EXPECT_EQ(t.place(), TablePlace::Static);
  EXPECT_EQ(t.size(), 16u);
  ASSERT_EQ(recordCount(), before + 1);
  EXPECT_STREQ(lastRecord().name, "static_plain");
  EXPECT_EQ(lastRecord().bytes, sizeof(Plain) * 16);
  EXPECT_EQ(lastRecord().place, TablePlace::Static);
}

TEST(TableStorage, HeapFormStartsZeroedLikeStaticStorage) {
  TableStorage<Plain, 64, true> t("heap_plain");
  ASSERT_NE(t.data(), nullptr);
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(t.data());
  for (size_t i = 0; i < sizeof(Plain) * 64; i++) ASSERT_EQ(bytes[i], 0u) << "byte " << i;
  // The host has no PSRAM, so the heap form says it fell back to internal RAM.
  EXPECT_EQ(t.place(), TablePlace::Internal);
  EXPECT_EQ(lastRecord().place, TablePlace::Internal);
  EXPECT_EQ(lastRecord().bytes, sizeof(Plain) * 64);
}

TEST(TableStorage, HeapFormRunsEachElementsConstructor) {
  TableStorage<Marked, 10, true> t("heap_marked");
  for (size_t i = 0; i < 10; i++) EXPECT_EQ(t[i].mark, 0xC0FFEEu) << "element " << i;
}

TEST(TableStorage, IndexingAndDataAgreeInBothForms) {
  TableStorage<int, 8, false> s("idx_static");
  TableStorage<int, 8, true> h("idx_heap");
  for (int i = 0; i < 8; i++) {
    s[i] = i * 3;
    h[i] = i * 3;
  }
  for (int i = 0; i < 8; i++) {
    EXPECT_EQ(s.data()[i], i * 3);
    EXPECT_EQ(h.data()[i], i * 3);
    EXPECT_EQ(&h[i], h.data() + i);   // contiguous, so memset/qsort over data() see every element
  }
  const TableStorage<int, 8, true>& ch = h;
  EXPECT_EQ(ch[7], 21);
}

TEST(TableStorage, BytesAreSummedPerPlace) {
  const uint32_t before = offband::tableBytes(TablePlace::Internal);
  TableStorage<uint32_t, 100, true> a("sum_a");
  TableStorage<uint8_t, 7, true> b("sum_b");
  EXPECT_EQ(offband::tableBytes(TablePlace::Internal), before + 400u + 7u);
}

TEST(TableStorage, PlaceNamesAreTheLoggedWords) {
  EXPECT_STREQ(offband::tablePlaceName(TablePlace::Static), "static");
  EXPECT_STREQ(offband::tablePlaceName(TablePlace::Psram), "psram");
  EXPECT_STREQ(offband::tablePlaceName(TablePlace::Internal), "internal");
}

// ---- negative ----

TEST(TableStorageDeathTest, AnAllocationThatCantBeMetStopsInsteadOfRunningOnNull) {
  // ~1 PiB: no host can calloc it, so the constructor must stop, not hand out nullptr.
  struct Huge {
    uint8_t b[1u << 20];
  };
  using TooBig = TableStorage<Huge, (size_t(1) << 30), true>;
  EXPECT_DEATH({ TooBig t("too_big"); (void)t; }, "");
}

// #2747: the heap tableAlloc() sees during global construction. On quad-PSRAM
// boards the chip is up but not yet on the heap; the PSRAM attempt only succeeds
// once it has been added. The log records the order the hooks were called in.
namespace fake {
bool up = false;
bool in_heap = false;
int adds = 0;
char log[16];
size_t log_n = 0;
uint8_t psram_block[64];
uint8_t internal_block[64];

void reset(bool chip_up, bool on_heap) {
  up = chip_up;
  in_heap = on_heap;
  adds = 0;
  log_n = 0;
  memset(log, 0, sizeof log);
}
void note(char c) {
  if (log_n < sizeof log - 1) log[log_n++] = c;
}
bool psramUp() { note('u'); return up; }
bool psramInHeap() { note('h'); return in_heap; }
bool addPsram() {
  note('A');
  adds++;
  if (up) in_heap = true;
  return up;
}
void* allocPsram(size_t n) {
  note('P');
  return (in_heap && n <= sizeof psram_block) ? psram_block : nullptr;
}
void* allocInternal(size_t n) {
  note('I');
  return n <= sizeof internal_block ? internal_block : nullptr;
}
const offband::TableHeap kQuad = {psramUp, psramInHeap, addPsram, allocPsram, allocInternal};
}  // namespace fake

TEST(TableAlloc, QuadPsramIsPutOnTheHeapBeforeTheTableAsksForIt) {
  fake::reset(true, false);   // WR2 during global construction
  TablePlace place = TablePlace::Static;
  void* p = offband::tableAllocWith(fake::kQuad, 32, &place);
  EXPECT_EQ(p, fake::psram_block);
  EXPECT_EQ(place, TablePlace::Psram);
  EXPECT_EQ(fake::adds, 1);
  EXPECT_STREQ(fake::log, "uhAP");   // added before the PSRAM attempt, not after
}

TEST(TableAlloc, PsramAlreadyOnTheHeapIsNotAddedAgain) {
  fake::reset(true, true);    // octal: CONFIG_SPIRAM_BOOT_INIT did it
  TablePlace place = TablePlace::Static;
  EXPECT_EQ(offband::tableAllocWith(fake::kQuad, 32, &place), fake::psram_block);
  EXPECT_EQ(place, TablePlace::Psram);
  EXPECT_EQ(fake::adds, 0);
  // A second table finds it on the heap too.
  EXPECT_EQ(offband::tableAllocWith(fake::kQuad, 16, &place), fake::psram_block);
  EXPECT_EQ(fake::adds, 0);
}

TEST(TableAlloc, OnlyTheFirstTableAddsPsram) {
  fake::reset(true, false);
  TablePlace place = TablePlace::Static;
  offband::tableAllocWith(fake::kQuad, 32, &place);   // contacts
  offband::tableAllocWith(fake::kQuad, 8, &place);    // sort_array
  offband::tableAllocWith(fake::kQuad, 16, &place);   // offline_queue
  EXPECT_EQ(fake::adds, 1);
  EXPECT_EQ(place, TablePlace::Psram);
}

TEST(TableAlloc, NoPsramChipFallsBackToInternalWithoutAddingAnything) {
  fake::reset(false, false);  // the chip wasn't found
  TablePlace place = TablePlace::Static;
  EXPECT_EQ(offband::tableAllocWith(fake::kQuad, 32, &place), fake::internal_block);
  EXPECT_EQ(place, TablePlace::Internal);
  EXPECT_EQ(fake::adds, 0);
  EXPECT_STREQ(fake::log, "uPI");
}

TEST(TableAlloc, PsramTooSmallFallsBackToInternal) {
  fake::reset(true, false);
  TablePlace place = TablePlace::Static;
  EXPECT_EQ(offband::tableAllocWith(fake::kQuad, 48 + sizeof fake::psram_block, &place), nullptr);
  EXPECT_EQ(place, TablePlace::Internal);   // neither fits: the caller stops the boot
  fake::reset(true, false);
  EXPECT_EQ(offband::tableAllocWith(fake::kQuad, sizeof fake::psram_block, &place), fake::psram_block);
}

TEST(TableAlloc, OctalAndNoPsramBuildsHaveNoAddHooks) {
  // The shape kHeap takes on CONFIG_SPIRAM_BOOT_INIT builds and builds without PSRAM.
  fake::reset(true, false);
  const offband::TableHeap no_hooks = {nullptr, nullptr, nullptr, fake::allocPsram, fake::allocInternal};
  TablePlace place = TablePlace::Static;
  EXPECT_EQ(offband::tableAllocWith(no_hooks, 32, &place), fake::internal_block);
  EXPECT_EQ(place, TablePlace::Internal);
  EXPECT_EQ(fake::adds, 0);
  EXPECT_STREQ(fake::log, "PI");
}

TEST(TableAlloc, TheHostHeapStillServesTablesThroughTableAlloc) {
  TablePlace place = TablePlace::Static;
  void* p = offband::tableAlloc(24, &place);
  ASSERT_NE(p, nullptr);
  EXPECT_EQ(place, TablePlace::Internal);
  offband::tableFree(p);
}

TEST(TableStorage, TheRecordListStopsAtItsCapacityWithoutOverrunning) {
  // Last on purpose: fills the shared list.
  while (recordCount() < offband::kTableRecordsMax) offband::tableNote("filler", 1, TablePlace::Static);
  ASSERT_EQ(recordCount(), offband::kTableRecordsMax);
  offband::tableNote("one_too_many", 1, TablePlace::Static);
  EXPECT_EQ(recordCount(), offband::kTableRecordsMax);
  EXPECT_STRNE(lastRecord().name, "one_too_many");
  // A table built after the list is full still works; it just isn't listed.
  TableStorage<int, 4, true> t("unlisted");
  t[3] = 9;
  EXPECT_EQ(t[3], 9);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  ::testing::GTEST_FLAG(death_test_style) = "threadsafe";
  return RUN_ALL_TESTS();
}
