#include "core/db_convert.hpp"
#include "core/db_fs.hpp"

#include "enums/Ribbon.hpp"
#include "personal/personal.hpp"
#include "pkx/PK7.hpp"
#include "pkx/PK8.hpp"
#include "pkx/PK9.hpp"
#include "sav/Sav.hpp"
#include "utils/i18n.hpp"
#include "utils/VersionTables.hpp"
#include "wcx/WCX.hpp"

#include <cstdio>

namespace db::convert
{
    namespace
    {
        using pksm::GameVersion;
        using pksm::Generation;

        // ---- A stand-in "save" that only answers the trainer questions the conversion
        // asks (name, gender, language, region, game). PKSM-Core's conversions take a save
        // to read those from; the Switch app has no game save, so the trainer profile plays
        // that part. Everything else is a harmless default the conversions never use.
        class TrainerSav final : public pksm::Sav
        {
        public:
            explicit TrainerSav(const Trainer& t)
                : Sav(std::shared_ptr<u8[]>(new u8[16]{}), 16), t(t)
            {
            }

            void finishEditing() override {}
            void beginEditing() override {}
            u16 TID() const override { return 0; }
            void TID(u16) override {}
            u16 SID() const override { return 0; }
            void SID(u16) override {}
            GameVersion version() const override { return GameVersion::SL; }
            void version(GameVersion) override {}
            pksm::Gender gender() const override
            {
                return t.female ? pksm::Gender::Female : pksm::Gender::Male;
            }
            void gender(pksm::Gender) override {}
            u8 subRegion() const override { return t.subRegion; }
            void subRegion(u8) override {}
            u8 country() const override { return t.country; }
            void country(u8) override {}
            u8 consoleRegion() const override { return t.consoleRegion; }
            void consoleRegion(u8) override {}
            pksm::Language language() const override { return (pksm::Language)t.language; }
            void language(pksm::Language) override {}
            std::string otName() const override { return t.name; }
            void otName(const std::string_view&) override {}
            u32 money() const override { return 0; }
            void money(u32) override {}
            u32 BP() const override { return 0; }
            void BP(u32) override {}
            u8 badges() const override { return 0; }
            u16 playedHours() const override { return 0; }
            void playedHours(u16) override {}
            u8 playedMinutes() const override { return 0; }
            void playedMinutes(u8) override {}
            u8 playedSeconds() const override { return 0; }
            void playedSeconds(u8) override {}
            u8 currentBox() const override { return 0; }
            void currentBox(u8) override {}
            u8 unlockedBoxes() const override { return 0; }
            void unlockedBoxes(u8) override {}
            u8 legendBoxUnlockSize() const override { return 0; }
            u32 boxOffset(u8, u8) const override { return 0; }
            u32 partyOffset(u8) const override { return 0; }
            std::unique_ptr<pksm::PKX> pkm(u8) const override { return nullptr; }
            void pkm(const pksm::PKX&, u8) override {}
            std::unique_ptr<pksm::PKX> pkm(u8, u8) const override { return nullptr; }
            void pkm(const pksm::PKX&, u8, u8, bool) override {}
            void trade(pksm::PKX&, const Date&) const override {}
            std::unique_ptr<pksm::PKX> emptyPkm() const override { return nullptr; }
            void dex(const pksm::PKX&) override {}
            int dexSeen() const override { return 0; }
            int dexCaught() const override { return 0; }
            int currentGiftAmount() const override { return 0; }
            std::unique_ptr<pksm::WCX> mysteryGift(int) const override { return nullptr; }
            void mysteryGift(const pksm::WCX&, int&) override {}
            void cryptBoxData(bool) override {}
            std::string boxName(u8) const override { return ""; }
            void boxName(u8, const std::string_view&) override {}
            u8 boxWallpaper(u8) const override { return 0; }
            void boxWallpaper(u8, const u8) override {}
            u8 partyCount() const override { return 0; }
            void partyCount(u8) override {}
            int maxBoxes() const override { return 0; }
            size_t maxWondercards() const override { return 0; }
            Generation generation() const override { return Generation::NINE; }
            void item(const pksm::Item&, Pouch, u16) override {}
            std::unique_ptr<pksm::Item> item(Pouch, u16) const override { return nullptr; }
            SmallVector<std::pair<Pouch, int>, 15> pouches() const override { return {}; }
            SmallVector<std::pair<Pouch, std::span<const int>>, 15> validItems()
                const override
            {
                return {};
            }

        private:
            Trainer t;
        };

        constexpr pksm::Language LANG = pksm::Language::ENG;
        constexpr GameVersion GEN7    = GameVersion::UM; // Gen 7's limits: Ultra Sun / Moon

        std::string trainerPath() { return std::string(fs::ROOT_DIR) + "/trainer.txt"; }

        // A converted Pokemon goes back through the same checks a save slot gets on load.
        bool finish(const pksm::PKX& pk, PkxFormat want, Slot& out, std::string& why)
        {
            Slot s = Slot::fromPkx(pk);
            if (s.format != want || (s.flags & SLOT_CORRUPT) || !validLength(s.format, s.length))
            {
                why = std::string("The converted ") + formatName(want) +
                      " didn't pass the data check, so nothing was changed";
                return false;
            }
            out = s;
            return true;
        }

        std::string speciesName(pksm::Species s)
        {
            try
            {
                return i18n::species(LANG, s);
            }
            catch (...)
            {
                return "That Pokemon";
            }
        }

        // ---- PK8 -> PK7 (PKSM-Core has no such conversion).
        bool pk8ToPk7(const pksm::PK8& pk8, const Trainer& t, Slot& out, std::string& why)
        {
            const pksm::Species species = pk8.species();
            const std::string name      = speciesName(species);
            if (pk8.egg())
            {
                why = "Eggs can't be converted - hatch it first";
                return false;
            }
            // ---- Everything a Gen 7 game reads must exist in Gen 7, or nothing happens.
            if (species == pksm::Species::None ||
                (u16)species > (u16)pksm::VersionTables::maxSpecies(GEN7))
            {
                why = name + " doesn't exist in Gen 7";
                return false;
            }
            const u8 forms = pksm::VersionTables::formCount(GEN7, species);
            if (pk8.alternativeForm() >= std::max<u8>(forms, 1))
            {
                why = "This form of " + name + " doesn't exist in Gen 7";
                return false;
            }
            const auto& moves = pksm::VersionTables::availableMoves(GEN7);
            for (u8 i = 0; i < 4; i++)
            {
                for (pksm::Move m : {pk8.move(i), pk8.relearnMove(i)})
                {
                    if (m != pksm::Move::None && !moves.contains(m))
                    {
                        why = "It knows " + i18n::move(LANG, m) + ", which isn't in Gen 7";
                        return false;
                    }
                }
            }
            if (!pksm::VersionTables::availableAbilities(GEN7).contains(pk8.ability()))
            {
                why = "Its ability " + i18n::ability(LANG, pk8.ability()) + " isn't in Gen 7";
                return false;
            }
            if (pk8.heldItem() != 0 &&
                !pksm::VersionTables::availableItems(GEN7).contains(pk8.heldItem()))
            {
                why = "Its held item " + i18n::item(LANG, pk8.heldItem()) +
                      " isn't in Gen 7 - take it off first";
                return false;
            }
            if ((u8)pk8.ball() > (u8)pksm::VersionTables::maxBall(GEN7))
            {
                why = "Its " + i18n::ball(LANG, pk8.ball()) + " doesn't exist in Gen 7";
                return false;
            }

            auto pk7 = pksm::PKX::getPKM<pksm::PK7>(nullptr, pksm::PK7::BOX_LENGTH);
            if (!pk7)
            {
                why = "Couldn't create a PK7";
                return false;
            }
            // ---- Identity and stats, copied as they are.
            pk7->encryptionConstant(pk8.encryptionConstant());
            pk7->PID(pk8.PID());
            pk7->species(species);
            pk7->alternativeForm(pk8.alternativeForm());
            pk7->heldItem(pk8.heldItem());
            pk7->TID(pk8.TID());
            pk7->SID(pk8.SID());
            pk7->experience(pk8.experience());
            pk7->ability(pk8.ability());
            pk7->abilityNumber(pk8.abilityNumber());
            pk7->markValue(pk8.markValue());
            pk7->nature(pk8.nature());
            pk7->fatefulEncounter(pk8.fatefulEncounter());
            pk7->gender(pk8.gender());
            for (pksm::Stat st : {pksm::Stat::HP, pksm::Stat::ATK, pksm::Stat::DEF,
                     pksm::Stat::SPATK, pksm::Stat::SPDEF, pksm::Stat::SPD})
            {
                pk7->ev(st, pk8.ev(st));
                pk7->iv(st, pk8.iv(st));
                pk7->hyperTrain(st, pk8.hyperTrain(st));
            }
            for (u8 c = 0; c < 6; c++)
            {
                pk7->contest(c, pk8.contest(c));
            }
            pk7->pkrs(pk8.pkrs());
            for (u8 i = 0; i < 4; i++)
            {
                pk7->move(i, pk8.move(i));
                pk7->PP(i, pk8.PP(i));
                pk7->PPUp(i, pk8.PPUp(i));
                pk7->relearnMove(i, pk8.relearnMove(i));
            }
            pk7->egg(false);
            pk7->nicknamed(pk8.nicknamed());
            pk7->nickname(pk8.nickname());
            pk7->otName(pk8.otName());
            pk7->otGender(pk8.otGender());
            pk7->otFriendship(pk8.otFriendship());
            pk7->htName(pk8.htName());
            pk7->htGender(pk8.htGender());
            pk7->htFriendship(pk8.htFriendship());
            pk7->currentHandler(pk8.currentHandler());
            pk7->metDate(pk8.metDate());
            pk7->eggDate(pk8.eggDate());
            pk7->metLevel(pk8.metLevel());
            pk7->ball(pk8.ball());

            // ---- Origin. Games up to Gen 7 (and the Virtual Console games) are known to
            // Gen 7, so their origin and locations are kept. A Gen 8/9 origin isn't: Gen 7
            // shows it as Ultra Moon, and its met / egg locations (whose numbers mean other
            // places in Gen 7) become the transfer location 30001, as for transferred
            // Pokemon. The original is in the originals archive.
            const u8 v            = (u8)pk8.version();
            const bool knownToG7  = v >= 1 && v <= 41 && v != 34; // 34 = GO (LGPE only)
            constexpr u16 TRANSFER = 30001;
            if (knownToG7)
            {
                pk7->version(pk8.version());
                pk7->metLocation(pk8.metLocation());
                pk7->eggLocation(pk8.eggLocation());
            }
            else
            {
                pk7->version(GEN7);
                pk7->metLocation(TRANSFER);
                pk7->eggLocation(pk8.eggDate().year() != 0 ? TRANSFER : 0);
            }
            // Gen 8/9 added languages Gen 7 doesn't have: those show as English.
            const u8 lang = (u8)pk8.language();
            pk7->language(lang >= 1 && lang <= 10 && lang != 6 ? pk8.language()
                                                                : pksm::Language::ENG);
            // Gen 6/7 region data: the converting trainer's, like a Bank transfer.
            pk7->country(t.country);
            pk7->region(t.subRegion);
            pk7->consoleRegion(t.consoleRegion);
            pk7->geoCountry(0, t.country);
            pk7->geoRegion(0, t.subRegion);

            // ---- Ribbons Gen 7 has are kept; Gen 8/9 ribbons and marks are dropped.
            for (u32 i = 0; i <= u32(pksm::Ribbon::Partner); i++)
            {
                const pksm::Ribbon r(i);
                if (pk8.hasRibbon(r) && pk7->hasRibbon(r) && pk8.ribbon(r))
                {
                    pk7->ribbon(r, true);
                }
            }
            // Dropped entirely: Tera type, Dynamax level / Gigantamax, Gen 8/9 memories,
            // stat nature (mints), and anything else PK7 has no field for.

            pk7->refreshChecksum();
            return finish(*pk7, PkxFormat::PK7, out, why);
        }
    }

    // ---- trainer profile -----------------------------------------------------------------

    bool loadTrainer(Trainer& out)
    {
        out       = Trainer{};
        auto data = fs::readFile(trainerPath(), 1024);
        if (!data)
        {
            return false;
        }
        std::string text(data->begin(), data->end());
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) nl = text.size();
            std::string line = text.substr(pos, nl - pos);
            pos              = nl + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
            const int n           = std::atoi(val.c_str());
            if (key == "name" && !val.empty()) out.name = val.substr(0, 24);
            else if (key == "female") out.female = n != 0;
            else if (key == "language" && n >= 1 && n <= 10 && n != 6) out.language = (u8)n;
            else if (key == "country" && n >= 0 && n <= 255) out.country = (u8)n;
            else if (key == "subRegion" && n >= 0 && n <= 255) out.subRegion = (u8)n;
            else if (key == "consoleRegion" && n >= 0 && n <= 6) out.consoleRegion = (u8)n;
        }
        return true;
    }

    bool saveTrainer(const Trainer& t)
    {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "female=%d\nlanguage=%u\ncountry=%u\nsubRegion=%u\nconsoleRegion=%u\n", t.female ? 1 : 0,
            t.language, t.country, t.subRegion, t.consoleRegion);
        std::string name;
        for (char c : t.name) name += (c == '\n' || c == '\r') ? ' ' : c;
        const std::string text = "name=" + name + "\n" + buf;
        fs::mkdirs(fs::ROOT_DIR);
        return fs::writeFileAtomic(trainerPath(), (const uint8_t*)text.data(), text.size());
    }

    // ---- conversions ---------------------------------------------------------------------

    bool toPK9(const Slot& in, const Trainer& t, Slot& out, std::string& why)
    {
        if (in.empty() || !in.movable())
        {
            why = "That Pokemon can't be converted";
            return false;
        }
        if (in.format == PkxFormat::PK9)
        {
            why = "It's already a PK9";
            return false;
        }
        try
        {
            auto pk = in.toPkx();
            if (!pk)
            {
                why = "Its data couldn't be read";
                return false;
            }
            if (pk->egg())
            {
                why = "Eggs can't be converted - hatch it first";
                return false;
            }
            TrainerSav sav(t);
            auto pk9 = pk->convertToG9(sav);
            if (!pk9 || pk9->generation() != Generation::NINE)
            {
                why = speciesName(pk->species()) + " can't be converted to PK9";
                return false;
            }
            // Only Pokemon Scarlet / Violet can actually hold.
            if (!pksm::PersonalSV::isPresentInGame(pk9->formSpecies()))
            {
                why = speciesName(pk->species()) + " (this form) isn't in Scarlet / Violet";
                return false;
            }
            return finish(*pk9, PkxFormat::PK9, out, why);
        }
        catch (const std::exception& e)
        {
            why = std::string("Conversion failed: ") + e.what();
            return false;
        }
        catch (...)
        {
            why = "Conversion failed";
            return false;
        }
    }

    bool toPK7(const Slot& in, const Trainer& t, Slot& out, std::string& why)
    {
        if (in.empty() || !in.movable())
        {
            why = "That Pokemon can't be converted";
            return false;
        }
        if (in.format <= PkxFormat::PK7)
        {
            out = in; // already fine for a 3DS
            return true;
        }
        try
        {
            auto pk = in.toPkx();
            if (!pk)
            {
                why = "Its data couldn't be read";
                return false;
            }
            std::unique_ptr<pksm::PK8> pk8;
            if (in.format == PkxFormat::PK9)
            {
                TrainerSav sav(t);
                pk8 = pk->convertToG8(sav);
            }
            else if (auto* p = dynamic_cast<pksm::PK8*>(pk.get()))
            {
                pk8.reset(static_cast<pksm::PK8*>(pk.release()));
                (void)p;
            }
            if (!pk8)
            {
                why = speciesName(pk ? pk->species() : pksm::Species::None) +
                      " can't be converted down";
                return false;
            }
            return pk8ToPk7(*pk8, t, out, why);
        }
        catch (const std::exception& e)
        {
            why = std::string("Conversion failed: ") + e.what();
            return false;
        }
        catch (...)
        {
            why = "Conversion failed";
            return false;
        }
    }
}
