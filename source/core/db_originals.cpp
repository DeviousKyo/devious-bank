#include "core/db_originals.hpp"
#include "core/db_fs.hpp"
#include "core/db_summary.hpp"

#include "utils/crypto.hpp"

#include <cstdio>

namespace db::originals
{
    namespace
    {
        std::string dir() { return std::string(fs::ROOT_DIR) + "/.originals"; }

        std::string extOf(PkxFormat f)
        {
            std::string e = formatName(f); // "PK7"
            for (char& c : e) c = (char)(c | 0x20);
            return e;                      // "pk7"
        }

        std::string hexSha(const Slot& s)
        {
            const auto h = pksm::crypto::sha256({s.data.data(), s.length});
            static const char* HEX = "0123456789abcdef";
            std::string out;
            out.reserve(64);
            for (uint8_t b : h)
            {
                out += HEX[b >> 4];
                out += HEX[b & 15];
            }
            return out;
        }

        // Keeps the index one record per line: no newlines or separators from names.
        std::string clean(const std::string& s)
        {
            std::string out;
            for (char c : s) out += (c == '\n' || c == '\r' || c == '\t' || c == '|') ? ' ' : c;
            return out;
        }

        void appendIndex(const std::string& line)
        {
            fs::File f(dir() + "/index.txt", "a");
            if (f)
            {
                std::fputs((line + "\n").c_str(), f.get());
            }
        }
    }

    bool archive(const Slot& s, const std::string& source)
    {
        if (s.empty() || s.length == 0 || s.length > SLOT_DATA_MAX)
        {
            return true;
        }
        const std::string name = hexSha(s) + "." + extOf(s.format);
        const std::string path = dir() + "/" + name;
        if (fs::exists(path))
        {
            return true; // this exact Pokemon is already archived
        }
        if (!fs::mkdirs(dir()) || !fs::writeFileVerified(path, s.data.data(), s.length))
        {
            return false;
        }
        std::string species = "?";
        try
        {
            species = ui::buildCell(s).name;
        }
        catch (...)
        {
        }
        appendIndex(fs::timestamp() + " | " + clean(source) + " | " + name + " | " +
                    clean(species));
        return true;
    }

    int archiveAll(const std::vector<Slot>& slots, const std::string& source)
    {
        int failed = 0;
        for (const Slot& s : slots)
        {
            failed += archive(s, source) ? 0 : 1;
        }
        return failed;
    }

    bool sweepOnce(const Bank& bank, std::string& err)
    {
        const std::string marker = dir() + "/.swept";
        if (fs::exists(marker))
        {
            return true;
        }
        int failed = 0;
        for (int b = 0; b < bank.boxCount(); b++)
        {
            for (const Slot& s : bank.box(b).slots)
            {
                failed += archive(s, "In the bank when the archive started") ? 0 : 1;
            }
        }
        if (failed > 0)
        {
            err = std::to_string(failed) + " Pokemon couldn't be copied to the originals "
                  "archive (SD card full?). It will try again next time.";
            return false;
        }
        const char done[] = "originals sweep complete\n";
        if (!fs::writeFileVerified(marker, (const uint8_t*)done, sizeof(done) - 1))
        {
            err = "Couldn't finish the originals archive; it will try again next time.";
            return false;
        }
        return true;
    }
}
