#include "core/db_bank.hpp"
#include "core/db_backup.hpp"
#include "core/db_fs.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace db
{
    namespace
    {
        void wr16(uint8_t* p, uint16_t v)
        {
            p[0] = v & 0xFF;
            p[1] = v >> 8;
        }
        void wr32(uint8_t* p, uint32_t v)
        {
            for (int i = 0; i < 4; i++)
            {
                p[i] = (v >> (8 * i)) & 0xFF;
            }
        }
        uint16_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }
        uint32_t rd32(const uint8_t* p)
        {
            return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
        }
    }

    void Bank::createDefault(int count)
    {
        boxes.assign(count, Box{});
        for (int i = 0; i < count; i++)
        {
            boxes[i].name = "Bank " + std::to_string(i + 1);
        }
    }

    std::vector<uint8_t> Bank::serialize() const
    {
        std::vector<uint8_t> out(HEADER_SIZE + boxes.size() * BOX_RECORD_SIZE, 0);
        wr32(&out[0x00], MAGIC);
        wr16(&out[0x04], VERSION);
        wr16(&out[0x06], (uint16_t)boxes.size());
        wr32(&out[0x08], SLOT_RECORD_SIZE);

        uint8_t* p = out.data() + HEADER_SIZE;
        for (const Box& b : boxes)
        {
            std::memcpy(p, b.name.data(), std::min(b.name.size(), BOX_NAME_SIZE - 1));
            p += BOX_NAME_SIZE;
            for (const Slot& s : b.slots)
            {
                p[0] = (uint8_t)s.format;
                p[1] = s.flags;
                wr16(p + 2, s.empty() ? 0 : s.length);
                if (!s.empty())
                {
                    std::memcpy(p + 4, s.data.data(), SLOT_DATA_MAX);
                }
                p += SLOT_RECORD_SIZE;
            }
        }
        wr32(&out[0x0C], fs::crc32(out.data() + HEADER_SIZE, out.size() - HEADER_SIZE));
        return out;
    }

    bool Bank::deserialize(const std::vector<uint8_t>& file, std::string& err)
    {
        if (file.size() < HEADER_SIZE || rd32(&file[0]) != MAGIC)
        {
            err = "Not a Devious Bank file";
            return false;
        }
        const uint16_t version = rd16(&file[4]);
        if (version != 1 && version != VERSION)
        {
            err = "Unsupported bank version " + std::to_string(version) +
                  " (made by a newer Devious Bank?)";
            return false;
        }
        // Version 1 records hold 232 data bytes, version 2 hold SLOT_DATA_MAX.
        const size_t recordSize = version == 1 ? V1_SLOT_RECORD_SIZE : SLOT_RECORD_SIZE;
        const size_t dataSize   = recordSize - 4;
        const size_t boxSize    = BOX_NAME_SIZE + BOX_SLOTS * recordSize;
        const uint16_t count    = rd16(&file[6]);
        if (rd32(&file[8]) != recordSize || count == 0 || count > MAX_BOXES)
        {
            err = "Bank header is invalid";
            return false;
        }
        if (file.size() != HEADER_SIZE + count * boxSize)
        {
            err = "Bank file size is wrong (truncated?)";
            return false;
        }
        if (rd32(&file[0x0C]) != fs::crc32(file.data() + HEADER_SIZE, file.size() - HEADER_SIZE))
        {
            err = "Bank CRC mismatch (file damaged)";
            return false;
        }

        std::vector<Box> loaded(count);
        const uint8_t* p = file.data() + HEADER_SIZE;
        for (Box& b : loaded)
        {
            b.name.assign((const char*)p, strnlen((const char*)p, BOX_NAME_SIZE));
            p += BOX_NAME_SIZE;
            for (Slot& s : b.slots)
            {
                const uint8_t fmt = p[0];
                s.flags           = p[1];
                s.length          = rd16(p + 2);
                std::memcpy(s.data.data(), p + 4, dataSize); // the rest stays zero
                if (fmt > (uint8_t)PkxFormat::PK9 || (version == 1 && fmt > (uint8_t)PkxFormat::PK7))
                {
                    // Unknown format from a future version: keep bytes, lock the slot.
                    s.format = PkxFormat::PK9;
                    s.flags |= SLOT_CORRUPT;
                }
                else
                {
                    s.format = (PkxFormat)fmt;
                    if (!s.empty() && !validLength(s.format, s.length))
                    {
                        s.flags |= SLOT_CORRUPT;
                    }
                }
                if (s.length > dataSize)
                {
                    s.length = (uint16_t)dataSize;
                    s.flags |= SLOT_CORRUPT;
                }
                p += recordSize;
            }
        }
        boxes         = std::move(loaded);
        loadedVersion = version;
        return true;
    }

    bool Bank::load(const std::string& filePath, std::string& err)
    {
        path          = filePath;
        last          = Rollback{}; // a rollback only ever applies to the file it was saved to
        isDirty       = false;
        isReadOnly    = false;
        loadedVersion = VERSION;
        roReason.clear();

        const bool mainExists = fs::exists(path);
        const bool bakExists  = fs::exists(path + ".bak");
        if (!mainExists && !bakExists)
        {
            createDefault(DEFAULT_BOXES);
            isDirty = true; // written on first save
            return true;
        }

        std::string mainErr;
        if (mainExists)
        {
            auto data = fs::readFile(path, HEADER_SIZE + MAX_BOXES * BOX_RECORD_SIZE);
            if (data && deserialize(*data, mainErr))
            {
                return true;
            }
            if (!data)
            {
                mainErr = "Could not read bank file";
            }
        }

        std::string bakErr;
        if (bakExists)
        {
            auto data = fs::readFile(path + ".bak", HEADER_SIZE + MAX_BOXES * BOX_RECORD_SIZE);
            if (data && deserialize(*data, bakErr))
            {
                // Recovered from the previous version. Keep the damaged main file untouched
                // until the user saves, and tell them.
                err = "bank.dbk damaged (" + mainErr + "); loaded bank.dbk.bak";
                isDirty = true;
                return true;
            }
        }

        // A bank file exists but nothing could be parsed: never overwrite it.
        createDefault(1);
        isReadOnly = true;
        roReason   = mainErr.empty() ? bakErr : mainErr;
        err        = "Bank could not be loaded: " + roReason;
        return false;
    }

    bool Bank::save(std::string& err)
    {
        if (isReadOnly)
        {
            err = "Bank is read-only: " + roReason;
            return false;
        }
        if (!fs::mkdirs(fs::ROOT_DIR))
        {
            err = "Could not create " + std::string(fs::ROOT_DIR);
            return false;
        }

        // Remember the files exactly as they are, so rollbackLastSave() can put them back if
        // the game save written after this fails.
        last = Rollback{};
        Rollback next;
        const size_t maxSize = HEADER_SIZE + MAX_BOXES * BOX_RECORD_SIZE;
        next.hadMain         = fs::exists(path);
        if (next.hadMain)
        {
            auto old = fs::readFile(path, maxSize);
            if (!old)
            {
                err = "Could not read the existing bank file";
                return false;
            }
            next.main = std::move(*old);
        }
        const std::string bak = path + ".bak";
        if (fs::exists(bak))
        {
            // Unreadable: rollback then removes the .bak instead of restoring it, so it can
            // never hold the undone version (a later load could fall back to it).
            if (auto old = fs::readFile(bak, maxSize))
            {
                next.hadBak = true;
                next.bak    = std::move(*old);
            }
        }

        // First write of the session: keep a timestamped copy of the bank as it was.
        if (!backedUpSession && next.hadMain)
        {
            BackupResult b = createBackup("BANK", "bank.dbk", next.main.data(), next.main.size());
            if (!b.ok)
            {
                err = b.error;
                return false;
            }
            backedUpSession = true;
        }

        std::vector<uint8_t> image = serialize();
        if (!fs::writeFileAtomic(path, image.data(), image.size()))
        {
            err = "Writing bank failed (previous bank kept)";
            return false;
        }
        next.dirty.reserve(boxes.size());
        for (Box& b : boxes)
        {
            next.dirty.push_back(b.dirty);
            b.dirty.fill(false);
        }
        next.valid = true;
        last       = std::move(next);
        isDirty    = false;
        return true;
    }

    bool Bank::upgradeIfNeeded(std::string& err)
    {
        if (!needsUpgrade())
        {
            return true;
        }
        // Moves made before the upgrade would be saved with it; there are none at startup,
        // which is where the apps call this.
        const std::vector<uint8_t> expected = serialize(); // exactly what save() writes
        if (!save(err)) // backs up the version 1 file first (first save of the session)
        {
            err = "Couldn't upgrade the bank file (it was left as it was): " + err;
            return false;
        }
        // Verify: the new file must read back to exactly the same Pokemon.
        auto back = fs::readFile(path, HEADER_SIZE + MAX_BOXES * BOX_RECORD_SIZE);
        Bank check;
        std::string checkErr;
        if (!back || *back != expected || !check.deserialize(*back, checkErr) ||
            check.boxCount() != boxCount())
        {
            std::string rbErr;
            rollbackLastSave(rbErr); // put the version 1 file back
            err = "The upgraded bank file didn't verify, so the old one was put back" +
                  (rbErr.empty() ? std::string() : " (" + rbErr + ")");
            return false;
        }
        for (int b = 0; b < boxCount(); b++)
        {
            for (int s = 0; s < BOX_SLOTS; s++)
            {
                const Slot& x = boxes[b].slots[s];
                const Slot& y = check.boxes[b].slots[s];
                if (x.format != y.format || x.flags != y.flags || x.length != y.length ||
                    x.data != y.data)
                {
                    std::string rbErr;
                    rollbackLastSave(rbErr);
                    err = "The upgraded bank file didn't match, so the old one was put back";
                    return false;
                }
            }
        }
        last          = Rollback{}; // nothing to undo: the upgrade is not a user save
        loadedVersion = VERSION;
        return true;
    }

    bool Bank::rollbackLastSave(std::string& err)
    {
        if (!last.valid)
        {
            err = "No bank save to undo";
            return false;
        }
        const size_t maxSize  = HEADER_SIZE + MAX_BOXES * BOX_RECORD_SIZE;
        const std::string bak = path + ".bak";

        if (last.hadMain)
        {
            // writeFileAtomic moves the version being undone to <path>.bak; fixed below.
            if (!fs::writeFileAtomic(path, last.main.data(), last.main.size()))
            {
                err = "Could not write the previous bank back";
                return false;
            }
            auto back = fs::readFile(path, maxSize);
            if (!back || *back != last.main)
            {
                err = "The restored bank file did not verify";
                return false;
            }

            // The .bak must not keep the undone version: if bank.dbk were damaged later,
            // load() would fall back to it and bring back Pokemon the game save still has.
            bool bakOk = false;
            if (last.hadBak)
            {
                bakOk = fs::writeFileVerified(bak, last.bak.data(), last.bak.size());
            }
            if (!bakOk)
            {
                std::remove(bak.c_str());
                bakOk = !fs::exists(bak);
            }
            if (!bakOk)
            {
                err = "The bank was put back, but bank.dbk.bak still holds the undone version";
                return false;
            }
        }
        else
        {
            // There was no bank file before (save() left any .bak untouched in that case).
            std::remove(path.c_str());
            if (fs::exists(path))
            {
                err = "Could not remove the new bank file";
                return false;
            }
        }

        // The moves are still in memory: mark them unsaved again so a retry writes them.
        for (size_t i = 0; i < boxes.size() && i < last.dirty.size(); i++)
        {
            for (int s = 0; s < BOX_SLOTS; s++)
            {
                boxes[i].dirty[s] = boxes[i].dirty[s] || last.dirty[i][s];
            }
        }
        isDirty = true;
        last    = Rollback{};
        return true;
    }
}
