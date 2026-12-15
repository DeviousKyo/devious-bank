// The Devious Bank storage file (<root>/bank.dbk: sdmc:/3ds/DB on 3DS, sdmc:/switch/DB on
// Switch; the same format on both).
//
// Binary layout, all integers little-endian:
//
//   Header (32 bytes)
//     0x00 char[4]  magic "DVBK"
//     0x04 u16      version (2; version 1 files are read and upgraded, see below)
//     0x06 u16      boxCount
//     0x08 u32      slot record size (380; 236 in version 1)
//     0x0C u32      CRC32 of everything after the header
//     0x10 u8[16]   reserved (0)
//   Box (repeated boxCount times)
//     0x00 char[32] box name, UTF-8, NUL padded
//     then 30 slot records of 380 bytes:
//       0x00 u8       format (0 empty, 1-9 = PK1..PK9)
//       0x01 u8       flags (SlotFlags)
//       0x02 u16      length of data actually used
//       0x04 u8[376]  raw decrypted Pokemon bytes (PKHeX .pkN layout), zero padded
//
// Version 1 had 232-byte data (Gen 1-7 only). A version 1 file loads unchanged into memory
// and upgradeIfNeeded() rewrites it as version 2 - after a timestamped backup of the old
// file, and verified by reading the new one back. Older app builds refuse version 2 files
// (as unreadable) instead of damaging them.
//
// Any record can be copied out as a standalone .pk1-.pk9 file by taking `length` bytes.
#pragma once

#include "core/db_slot.hpp"

#include <string>
#include <vector>

namespace db
{
    class Bank
    {
    public:
        static constexpr uint32_t MAGIC          = 0x4B425644; // "DVBK"
        static constexpr uint16_t VERSION        = 2;
        static constexpr size_t HEADER_SIZE      = 32;
        static constexpr size_t BOX_NAME_SIZE    = 32;
        static constexpr size_t SLOT_RECORD_SIZE = 4 + SLOT_DATA_MAX; // 380
        static constexpr size_t V1_SLOT_RECORD_SIZE = 4 + 232;        // version 1 files
        static constexpr size_t BOX_RECORD_SIZE  = BOX_NAME_SIZE + BOX_SLOTS * SLOT_RECORD_SIZE;
        static constexpr int DEFAULT_BOXES       = 50;
        static constexpr int MAX_BOXES           = 500;

        // Loads the bank, falling back to <path>.bak if the main file is damaged.
        // Creates a fresh bank only if neither file exists. If a file exists but cannot be
        // parsed, the bank opens read-only so it is never overwritten.
        bool load(const std::string& path, std::string& err);
        // Backs up the previous bank file once per session, then writes atomically.
        bool save(std::string& err);
        // Undoes the last successful save() on disk: puts bank.dbk (and bank.dbk.bak) back
        // exactly as they were before it, or removes bank.dbk if there was none, and
        // verifies the result. The in-memory bank keeps the user's moves and is marked
        // dirty again (with its per-box dirty flags) so a later save() retries them.
        // Used when the game save written after the bank fails. Only valid right after a
        // successful save(); returns false otherwise or if the files could not be put back.
        bool rollbackLastSave(std::string& err);
        // If the file loaded was version 1: writes it as version 2 (save() backs up the old
        // file first) and verifies the result by reading it back. Does nothing otherwise.
        // On failure the old file is left as it was and the bank stays usable in memory.
        bool upgradeIfNeeded(std::string& err);
        [[nodiscard]] bool needsUpgrade() const { return loadedVersion == 1 && !isReadOnly; }

        [[nodiscard]] int boxCount() const { return (int)boxes.size(); }
        [[nodiscard]] Box& box(int i) { return boxes[i]; }
        [[nodiscard]] const Box& box(int i) const { return boxes[i]; }
        [[nodiscard]] bool dirty() const { return isDirty; }
        void markDirty() { isDirty = true; }
        [[nodiscard]] bool readOnly() const { return isReadOnly; }
        [[nodiscard]] const std::string& readOnlyReason() const { return roReason; }

        [[nodiscard]] std::vector<uint8_t> serialize() const;
        // Parses a full file image. Returns false (and leaves *this untouched) on any error.
        bool deserialize(const std::vector<uint8_t>& file, std::string& err);

    private:
        void createDefault(int count);

        // What the last successful save() replaced, for rollbackLastSave().
        struct Rollback
        {
            bool valid   = false;
            bool hadMain = false;
            std::vector<uint8_t> main; // previous bank.dbk
            bool hadBak = false;
            std::vector<uint8_t> bak; // previous bank.dbk.bak, if it existed and was readable
            std::vector<std::array<bool, BOX_SLOTS>> dirty; // per-box flags save() cleared
        };
        Rollback last;

        std::vector<Box> boxes;
        std::string path;
        uint16_t loadedVersion = VERSION; // version of the file last loaded
        bool isDirty         = false;
        bool isReadOnly      = false;
        bool backedUpSession = false;
        std::string roReason;
    };
}
