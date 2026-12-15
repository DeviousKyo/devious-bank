#include "sw_app.hpp"

#include "core/db_fs.hpp"
#include "core/db_originals.hpp"
#include "core/db_selftest.hpp"

#include "utils/i18n.hpp"

#include <switch.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace sw
{
    using db::BOX_COLS;
    using db::BOX_ROWS;
    using db::BOX_SLOTS;
    using db::Pane;
    using db::Slot;
    using db::SlotRef;

    namespace
    {
        // ---- Layout (1280x720)
        constexpr int TILE_W  = 100;
        constexpr int TILE_H  = 92;
        constexpr int GAP     = 10;
        constexpr int GRID_X  = 40;
        constexpr int GRID_Y  = 104;
        constexpr int GRID_W  = BOX_COLS * TILE_W + (BOX_COLS - 1) * GAP; // 650
        constexpr int GRID_H  = BOX_ROWS * TILE_H + (BOX_ROWS - 1) * GAP; // 500
        constexpr int ARROW_W = 64;
        constexpr int HDR_Y   = 30;
        constexpr int HDR_H   = 56;
        constexpr int PANEL_X = 730;
        constexpr int PANEL_Y = 30;
        constexpr int PANEL_W = 510;
        constexpr int PANEL_H = 574;
        constexpr int FOOT_Y  = 628;

        constexpr int ICON_W = 64 * 3 / 2; // icons are 64x56, drawn at 1.5x
        constexpr int ICON_H = 56 * 3 / 2;

        // How long a status line stays before the hint comes back (frames, 60 per second).
        constexpr uint64_t STATUS_FRAMES = 240;

        bool sameOffer(const std::optional<db::trade::Offer>& a,
            const std::optional<db::trade::Offer>& b)
        {
            if (a.has_value() != b.has_value()) return false;
            return !a || db::trade::sameOffer(*a, *b);
        }

        // Display info for an offer: a summary for one slot, icons for a box.
        void describeOffer(const std::optional<db::trade::Offer>& o, db::ui::Summary& summary,
            std::array<int, BOX_SLOTS>& icons)
        {
            summary = db::ui::Summary{};
            icons.fill(db::ui::ICON_NONE);
            if (!o) return;
            if (db::trade::isBox(*o))
            {
                for (int i = 0; i < BOX_SLOTS; i++) icons[i] = db::ui::buildCell((*o)[i]).iconKey;
            }
            else if (!o->empty())
            {
                summary = db::ui::buildSummary(o->front());
            }
        }

        std::string ipText(const std::array<int, 4>& o)
        {
            char buf[20];
            std::snprintf(buf, sizeof(buf), "%d.%d.%d.%d", o[0], o[1], o[2], o[3]);
            return buf;
        }
    }

    // =====================================================================================
    // Lifecycle
    // =====================================================================================

    bool App::init(std::string& err)
    {
        if (R_FAILED(romfsInit()))
        {
            err = "Couldn't open the app's data (romfs)";
            return false;
        }
        romfsUp = true;
        input.init();
        if (!gfx.init(err))
        {
            return false;
        }
        gfxUp = true;

        progressFrame("Loading...");
        try
        {
            i18n::init(pksm::Language::ENG);
            i18nUp = true;
        }
        catch (...)
        {
            err = "Couldn't load the game text data";
            return false;
        }

        db::fs::mkdirs(db::fs::BACKUP_DIR);
        std::string bankErr;
        trainerSet = db::convert::loadTrainer(trainer);
        bank.load(db::fs::BANK_PATH, bankErr);
        if (bank.needsUpgrade())
        {
            // One time: bank format v1 -> v2, after a backup of the old file, verified.
            progressFrame("Upgrading the bank file...");
            std::string upErr;
            if (!bank.upgradeIfNeeded(upErr))
            {
                bankErr += (bankErr.empty() ? "" : "\n") + upErr;
            }
        }
        if (!bank.readOnly())
        {
            // One time: keep the original bytes of everything already in the bank.
            progressFrame("Archiving the original Pokemon data...");
            std::string swErr;
            if (!db::originals::sweepOnce(bank, swErr))
            {
                bankErr += (bankErr.empty() ? "" : "\n") + swErr;
            }
        }
        storage = std::make_unique<db::Storage>(bank, nullptr);
        if (!bankErr.empty())
        {
            showMessage(bankErr, bank.readOnly());
        }
        return true;
    }

    void App::fini()
    {
        tradeSession.reset(); // says goodbye to a trade partner and closes its sockets
        db::net::stop();
        setHomeBlocked(false);
        appletSetAutoSleepDisabled(false);
        storage.reset();
        if (gfxUp)
        {
            gfx.fini();
            gfxUp = false;
        }
        if (i18nUp)
        {
            i18n::exit();
            i18nUp = false;
        }
        if (romfsUp)
        {
            romfsExit();
            romfsUp = false;
        }
    }

    void App::run()
    {
        while (!quit && appletMainLoop())
        {
            frame++;
            input.update();
            if (tradeSession)
            {
                pumpTrade();
            }
            switch (state)
            {
                case State::BoxView:
                    inputBox();
                    break;
                case State::Menu:
                {
                    const uint32_t rep = input.repeat(), down = input.down();
                    const int n        = (int)menu.size();
                    if (rep & K_DOWN) menuCursor = (menuCursor + 1) % n;
                    if (rep & K_UP) menuCursor = (menuCursor + n - 1) % n;
                    if (down & K_A) runMenu(menu[menuCursor].act);
                    else if (down & (K_B | K_PLUS)) runMenu(Act::Back);
                    break;
                }
                case State::Message:
                    if (input.down() & (K_A | K_B)) state = messageReturn;
                    break;
                case State::Help:
                case State::Credits:
                    if (input.down() & (K_A | K_B | K_MINUS)) state = helpReturn;
                    break;
                case State::TradeWait:
                    inputTradeWait();
                    break;
                case State::TradeIp:
                    inputTradeIp();
                    break;
                case State::Trade:
                    inputTrade();
                    break;
            }
            render();
        }
    }

    // =====================================================================================
    // Actions
    // =====================================================================================

    void App::showMessage(const std::string& text, bool error)
    {
        if (state != State::Message)
        {
            messageReturn = state;
        }
        message      = text;
        messageError = error;
        state        = State::Message;
    }

    void App::setStatus(const std::string& text, Color c)
    {
        status      = text;
        statusColor = c;
        statusFrame = frame;
    }

    void App::progressFrame(const std::string& text)
    {
        gfx.begin();
        gfx.text(SCREEN_W / 2, SCREEN_H / 2 - 20, 32, col::TEXT, text, Align::Center);
        gfx.end();
    }

    void App::openMainMenu()
    {
        menu.clear();
        menuNote.clear();
        menu.push_back({"Save the bank", col::TEXT, Act::Save});
        menu.push_back({"Trade: host (wait for a partner)", col::TEXT, Act::TradeHost});
        menu.push_back({"Trade: join a host", col::TEXT, Act::TradeJoin});
        const Slot& here = storage->at(cursorRef());
        if (here.movable() && here.format != db::PkxFormat::PK9)
        {
            menu.push_back({"Convert this Pokemon to PK9...", col::SHINY, Act::ConvertPK9});
        }
        if (!here.empty())
        {
            menu.push_back({"Export this Pokemon as a file", col::TEXT, Act::ExportFile});
        }
        menu.push_back({"Trainer profile (for conversions)", col::TEXT, Act::TrainerMenu});
        menu.push_back({"Button guide", col::TEXT, Act::Help});
        menu.push_back({"Self-test", col::TEXT, Act::SelfTest});
        menu.push_back({"Credits", col::TEXT, Act::Credits});
        if (bank.dirty())
        {
            menu.push_back({"Save and exit", col::GOOD, Act::SaveExit});
            menu.push_back({"Exit without saving", col::WARN, Act::ExitNoSave});
        }
        else
        {
            menu.push_back({"Exit", col::TEXT, Act::Exit});
        }
        menu.push_back({"Back", col::DIM, Act::Back});
        menuTitle  = "Menu";
        menuCursor = 0;
        state      = State::Menu;
    }

    void App::runMenu(Act a)
    {
        switch (a)
        {
            case Act::Save:
            {
                state = State::BoxView;
                std::string err;
                if (saveBank(err))
                {
                    setStatus("Bank saved", col::GOOD);
                }
                else
                {
                    showMessage("Save failed: " + err, true);
                }
                break;
            }
            case Act::TradeHost:
                startTrade(true);
                break;
            case Act::TradeJoin:
                startTrade(false);
                break;
            case Act::SelfTest:
                state = State::BoxView;
                runSelfTest();
                break;
            case Act::Help:
                helpReturn = State::BoxView;
                state      = State::Help;
                break;
            case Act::Credits:
                helpReturn = State::BoxView;
                state      = State::Credits;
                break;
            case Act::SaveExit:
            {
                state = State::BoxView;
                std::string err;
                if (saveBank(err))
                {
                    quit = true;
                }
                else
                {
                    showMessage("Save failed, nothing was lost: " + err, true);
                }
                break;
            }
            case Act::ExitNoSave:
            case Act::Exit:
                quit = true; // nothing written; the bank file on the SD card is unchanged
                break;
            case Act::Back:
            case Act::KeepWaiting:
                state = tradeSession ? State::Trade : State::BoxView;
                break;
            case Act::ForceLeave:
            {
                // A locked trade never times out (it could be about to commit), so this is
                // the only way out when the partner disappears. Copy the log path first:
                // leaveTrade destroys the session that owns it.
                const std::string log = tradeSession ? tradeSession->tradeLogPath() : "";
                leaveTrade("You left a locked-in trade. It may or may not have completed on "
                           "the other system. Nothing changed here, and both Pokemon were "
                           "saved to the trade log: " + log,
                    true);
                break;
            }
            case Act::ConvertPK9:
                pendingConvert = cursorRef();
                if (!trainerSet)
                {
                    openTrainerMenu(); // conversions need it; continues to the question
                }
                else
                {
                    openConvertConfirm();
                }
                break;
            case Act::ConfirmConvert:
                doConvert();
                break;
            case Act::ConfirmDown:
                doDownConvert();
                break;
            case Act::ExportFile:
                state = State::BoxView;
                exportHere();
                break;
            case Act::TrainerMenu:
                pendingConvert.reset();
                openTrainerMenu();
                break;
            case Act::TrainerName:
                if (const auto n = askText(trainer.name, "Trainer name", "Name", 12); n && !n->empty())
                {
                    trainer.name = *n;
                }
                openTrainerMenu();
                break;
            case Act::TrainerGender:
                trainer.female = !trainer.female;
                openTrainerMenu();
                break;
            case Act::TrainerLanguage:
            {
                static const uint8_t ORDER[] = {2, 1, 3, 4, 5, 7, 8, 9, 10};
                size_t i = 0;
                while (i < sizeof(ORDER) && ORDER[i] != trainer.language) i++;
                trainer.language = ORDER[(i + 1) % sizeof(ORDER)];
                openTrainerMenu();
                break;
            }
            case Act::TrainerSave:
                if (!db::convert::saveTrainer(trainer))
                {
                    state = tradeSession ? State::Trade : State::BoxView;
                    showMessage("Couldn't save the trainer profile to the SD card", true);
                    break;
                }
                trainerSet = true;
                if (pendingConvert && !tradeSession)
                {
                    openConvertConfirm();
                }
                else
                {
                    state = tradeSession ? State::Trade : State::BoxView;
                    setStatus(tradeSession ? "Trainer saved - press A / X again to offer"
                                           : "Trainer profile saved",
                        col::GOOD);
                }
                break;
        }
    }

    // =====================================================================================
    // Conversion and export
    // =====================================================================================

    namespace
    {
        const char* languageName(uint8_t l)
        {
            switch (l)
            {
                case 1: return "Japanese";
                case 2: return "English";
                case 3: return "French";
                case 4: return "Italian";
                case 5: return "German";
                case 7: return "Spanish";
                case 8: return "Korean";
                case 9: return "Chinese (Simplified)";
                case 10: return "Chinese (Traditional)";
            }
            return "English";
        }

        // Shown before every conversion, up or down.
        constexpr const char* FLAG_WARNING =
            "Converted Pokemon don't carry the transfer data Pokemon HOME / Pokemon Bank add, "
            "so HOME, Bank or online play may flag or reject them.";
    }

    void App::openTrainerMenu()
    {
        const int keep = state == State::Menu && menuTitle == "Trainer profile" ? menuCursor : 0;
        menu.clear();
        menuNote = "Conversions record this trainer as the one who transferred the Pokemon "
                   "(like Poke Transporter / HOME do), and Gen 1/2 transfers take its language.";
        menu.push_back({"Name: " + trainer.name, col::TEXT, Act::TrainerName});
        menu.push_back({std::string("Gender: ") + (trainer.female ? "Female" : "Male"), col::TEXT,
            Act::TrainerGender});
        menu.push_back({std::string("Language: ") + languageName(trainer.language), col::TEXT,
            Act::TrainerLanguage});
        menu.push_back({"Save", col::GOOD, Act::TrainerSave});
        menu.push_back({"Back", col::DIM, Act::Back});
        menuTitle  = "Trainer profile";
        menuCursor = keep;
        state      = State::Menu;
    }

    void App::openConvertConfirm()
    {
        state = State::BoxView;
        if (!pendingConvert)
        {
            return;
        }
        const Slot& s = storage->at(*pendingConvert);
        Slot out;
        std::string why;
        if (!db::convert::toPK9(s, trainer, out, why))
        {
            pendingConvert.reset();
            showMessage("Can't convert: " + why, true);
            return;
        }
        menu.clear();
        menuNote = std::string("This can't be undone: the PK9 replaces this ") +
                   db::formatName(s.format) +
                   " in your bank. Its original data is kept in the originals archive "
                   "(sdmc:/switch/DB/.originals). " + FLAG_WARNING;
        menu.push_back({"Cancel", col::TEXT, Act::Back});
        menu.push_back({"Convert to PK9 - can't be undone", col::WARN, Act::ConfirmConvert});
        menuTitle  = "Convert " + db::ui::buildCell(s).name + " to PK9?";
        menuCursor = 0; // a stray A cancels
        state      = State::Menu;
    }

    void App::doConvert()
    {
        state = State::BoxView;
        if (!pendingConvert)
        {
            return;
        }
        const SlotRef where = *pendingConvert;
        pendingConvert.reset();
        const Slot before = storage->at(where);
        Slot after;
        std::string why;
        if (!db::convert::toPK9(before, trainer, after, why))
        {
            showMessage("Can't convert: " + why, true);
            return;
        }
        if (!db::originals::archive(before, "Before converting to PK9"))
        {
            showMessage("Couldn't copy the original to the originals archive, so nothing was "
                        "converted.",
                true);
            return;
        }
        if (!storage->replaceConverted(where, before, after, why))
        {
            showMessage("Can't convert: " + why, true);
            return;
        }
        invalidate();
        setStatus("Converted to PK9 - not saved yet (+ > Save the bank)", col::GOOD);
    }

    bool App::readyForPartner(bool wholeBox)
    {
        const db::PkxFormat limit = tradeSession->partnerMaxFormat();
        const SlotRef here        = cursorRef();
        std::vector<SlotRef> refs;
        if (wholeBox)
        {
            for (int i = 0; i < BOX_SLOTS; i++) refs.push_back(SlotRef{here.pane, here.box, i});
        }
        else
        {
            refs.push_back(here);
        }
        int needed = 0;
        for (const SlotRef& r : refs)
        {
            const Slot& s = storage->at(r);
            if (s.empty() || s.format <= limit)
            {
                continue;
            }
            if (!trainerSet)
            {
                openTrainerMenu(); // needed for converting; then press A / X again
                return false;
            }
            Slot out;
            std::string why;
            if (!db::convert::toPK7(s, trainer, out, why))
            {
                setStatus((wholeBox ? "Slot " + std::to_string(r.slot + 1) + ": " : std::string()) +
                              why + " (your partner is on a 3DS)",
                    col::WARN);
                return false;
            }
            needed++;
        }
        if (needed == 0)
        {
            return true;
        }
        pendingDownBox = wholeBox;
        menu.clear();
        menuNote = std::to_string(needed) + (needed == 1 ? " Pokemon is" : " Pokemon are") +
                   " newer than a 3DS can hold, so it has to be converted to PK7 first. That's "
                   "one-way and loses Gen 8/9-only data (Tera type, Dynamax, newer ribbons; a "
                   "Gen 8/9 origin shows as Ultra Moon). The originals are kept in the "
                   "originals archive. " + FLAG_WARNING;
        menu.push_back({"Cancel", col::TEXT, Act::Back});
        menu.push_back({"Convert to PK7 and offer", col::WARN, Act::ConfirmDown});
        menuTitle  = "Convert for your 3DS partner?";
        menuCursor = 0;
        state      = State::Menu;
        return false;
    }

    void App::doDownConvert()
    {
        state = State::Trade;
        if (!tradeSession || tradeSession->locked())
        {
            return;
        }
        const db::PkxFormat limit = tradeSession->partnerMaxFormat();
        const SlotRef here        = cursorRef();
        std::vector<SlotRef> refs;
        if (pendingDownBox)
        {
            for (int i = 0; i < BOX_SLOTS; i++) refs.push_back(SlotRef{here.pane, here.box, i});
        }
        else
        {
            refs.push_back(here);
        }
        // Convert everything first (nothing changes if any fails), then archive and apply.
        std::vector<std::pair<SlotRef, Slot>> done;
        for (const SlotRef& r : refs)
        {
            const Slot& s = storage->at(r);
            if (s.empty() || s.format <= limit) continue;
            Slot out;
            std::string why;
            if (!db::convert::toPK7(s, trainer, out, why))
            {
                setStatus(why, col::WARN);
                return;
            }
            done.emplace_back(r, out);
        }
        for (const auto& [r, out] : done)
        {
            const Slot before = storage->at(r);
            std::string why;
            if (!db::originals::archive(before, "Before converting to PK7 for a 3DS") ||
                !storage->replaceConverted(r, before, out, why))
            {
                invalidate();
                showMessage("Stopped converting: " +
                                (why.empty() ? std::string("couldn't write the originals archive")
                                             : why) +
                                ". Pokemon already converted stay converted (originals archived).",
                    true);
                return;
            }
        }
        invalidate();
        offerHere(pendingDownBox); // everything fits the partner now
    }

    void App::exportHere()
    {
        const Slot& s = storage->at(cursorRef());
        if (s.empty())
        {
            return;
        }
        std::string ext = db::formatName(s.format);
        for (char& c : ext) c = (char)(c | 0x20);
        std::string name = db::ui::buildCell(s).name;
        std::string clean;
        for (char c : name) clean += std::isalnum((unsigned char)c) ? c : '_';
        const std::string dir  = std::string(db::fs::ROOT_DIR) + "/export";
        const std::string path = dir + "/" + db::fs::timestamp() + "_" + clean + "." + ext;
        if (!db::fs::mkdirs(dir) || !db::fs::writeFileVerified(path, s.data.data(), s.length))
        {
            showMessage("Couldn't write " + path, true);
            return;
        }
        setStatus("Exported to " + path, col::GOOD);
    }

    bool App::saveBank(std::string& err)
    {
        if (!bank.dirty())
        {
            return true;
        }
        progressFrame("Saving...");
        if (!bank.save(err))
        {
            return false;
        }
        invalidate();
        return true;
    }

    void App::runSelfTest()
    {
        progressFrame("Running self-test...");
        const auto results = db::selftest::runAll();
        int passed         = 0;
        std::string full, failed;
        for (const auto& r : results)
        {
            passed += r.pass ? 1 : 0;
            full += std::string(r.pass ? "PASS  " : "FAIL  ") + r.name +
                    (r.detail.empty() ? "" : "  - " + r.detail) + "\n";
            if (!r.pass)
            {
                failed += "\nFAIL: " + r.name + (r.detail.empty() ? "" : " (" + r.detail + ")");
            }
        }
        const std::string path = std::string(db::fs::ROOT_DIR) + "/selftest_results.txt";
        db::fs::mkdirs(db::fs::ROOT_DIR);
        const bool saved =
            db::fs::writeFileVerified(path, (const uint8_t*)full.data(), full.size());
        std::string msg = "Self-test: " + std::to_string(passed) + " of " +
                          std::to_string(results.size()) + " passed." + failed;
        if (saved)
        {
            msg += "\nFull results: " + path;
        }
        showMessage(msg, passed != (int)results.size());
    }

    // =====================================================================================
    // Boxes
    // =====================================================================================

    SlotRef App::cursorRef() const { return SlotRef{Pane::Bank, boxIdx, cursor}; }

    int App::slotAt(int x, int y) const
    {
        if (x < GRID_X || y < GRID_Y || x >= GRID_X + GRID_W || y >= GRID_Y + GRID_H)
        {
            return -1;
        }
        const int c = (x - GRID_X) / (TILE_W + GAP);
        const int r = (y - GRID_Y) / (TILE_H + GAP);
        // The gaps between tiles count as nothing, so a tap between two isn't misread.
        if ((x - GRID_X) % (TILE_W + GAP) >= TILE_W || (y - GRID_Y) % (TILE_H + GAP) >= TILE_H)
        {
            return -1;
        }
        return r * BOX_COLS + c;
    }

    void App::invalidate()
    {
        cellsValid   = false;
        summaryValid = false;
    }

    void App::refreshCaches()
    {
        if (!cellsValid)
        {
            for (int i = 0; i < BOX_SLOTS; i++)
            {
                cells[i] = db::ui::buildCell(bank.box(boxIdx).slots[i]);
            }
            cellsValid = true;
        }
        if (!summaryValid)
        {
            summary      = db::ui::buildSummary(storage->at(cursorRef()));
            summaryValid = true;
        }
    }

    void App::moveCursor(uint32_t repeat)
    {
        int row = cursor / BOX_COLS, c = cursor % BOX_COLS;
        if (repeat & K_UP) row = (row + BOX_ROWS - 1) % BOX_ROWS;
        if (repeat & K_DOWN) row = (row + 1) % BOX_ROWS;
        if (repeat & K_LEFT) c = (c + BOX_COLS - 1) % BOX_COLS;
        if (repeat & K_RIGHT) c = (c + 1) % BOX_COLS;
        const int next = row * BOX_COLS + c;
        if (next != cursor)
        {
            cursor       = next;
            summaryValid = false;
        }
        if (repeat & K_L) changeBox(-1);
        if (repeat & K_R) changeBox(+1);
    }

    void App::changeBox(int delta)
    {
        const int n = bank.boxCount();
        if (n <= 0)
        {
            return;
        }
        boxIdx = (boxIdx + delta + n) % n;
        invalidate();
    }

    void App::inputBox()
    {
        const uint32_t down = input.down();
        moveCursor(input.repeat());

        const Touch& t = input.touch();
        if (t.began)
        {
            if (t.y >= HDR_Y && t.y < HDR_Y + HDR_H && t.x >= GRID_X && t.x < GRID_X + ARROW_W)
            {
                changeBox(-1);
            }
            else if (t.y >= HDR_Y && t.y < HDR_Y + HDR_H && t.x >= GRID_X + GRID_W - ARROW_W &&
                     t.x < GRID_X + GRID_W)
            {
                changeBox(+1);
            }
            else if (const int s = slotAt(t.x, t.y); s >= 0)
            {
                cursor       = s;
                summaryValid = false;
                pressA();
            }
        }

        if (down & K_A) pressA();
        if (down & K_B)
        {
            if (held)
            {
                held.reset();
                setStatus("Put back", col::DIM);
            }
        }
        if (down & K_PLUS) openMainMenu();
        if (down & K_MINUS)
        {
            helpReturn = State::BoxView;
            state      = State::Help;
        }
    }

    void App::pressA()
    {
        const SlotRef here = cursorRef();
        const Slot& s      = storage->at(here);
        std::string why;
        if (held)
        {
            if (*held == here)
            {
                held.reset();
                setStatus("Put back", col::DIM);
                return;
            }
            const bool swapping = !s.empty();
            if (storage->swap(*held, here, why))
            {
                held.reset();
                invalidate();
                setStatus(swapping ? "Swapped" : "Moved", col::GOOD);
            }
            else
            {
                setStatus(why, col::WARN);
            }
            return;
        }
        if (s.empty())
        {
            return;
        }
        if (!s.movable())
        {
            setStatus((s.flags & db::SLOT_CORRUPT) ? "This Pokemon's data is damaged, so it stays put"
                                                  : "This slot is locked",
                col::WARN);
            return;
        }
        if (storage->paneReadOnly(Pane::Bank, &why))
        {
            setStatus(why, col::WARN);
            return;
        }
        held     = here;
        heldIcon = db::ui::buildCell(s).iconKey; // not cells[]: L/R may have just changed box
        setStatus("Holding - press A on a slot to place it, B to put it back", col::HOLD);
    }

    // =====================================================================================
    // Trading (same flow as the 3DS app, source/ui/db_app.cpp)
    // =====================================================================================

    void App::setHomeBlocked(bool blocked)
    {
        if (blocked == homeBlocked)
        {
            return;
        }
        if (blocked)
        {
            appletBeginBlockingHomeButton(0);
        }
        else
        {
            appletEndBlockingHomeButton();
        }
        homeBlocked = blocked;
    }

    void App::startTrade(bool host)
    {
        held.reset();
        tradeRef.reset();
        tradeBox = false;
        shownMine.reset();
        shownTheirs.reset();
        describeOffer(std::nullopt, mineInfo, mineIcons);
        describeOffer(std::nullopt, theirsInfo, theirsIcons);
        peerCursor = 0;

        std::string room;
        if (host)
        {
            // Name the room others will see in their list. Cancel = don't host.
            std::string last = db::trade::loadRoomName();
            if (last.empty()) last = "Switch room";
            const auto typed = askText(last, "Name your trade room", "Room name", 20);
            if (!typed && keyboardFailed)
            {
                room = last; // no keyboard here (e.g. some emulators): use the last name
            }
            else if (!typed)
            {
                state = State::BoxView;
                setStatus("Hosting cancelled", col::DIM);
                return;
            }
            else
            {
                room = typed->empty() ? last : *typed;
            }
            db::trade::saveRoomName(room);
        }

        progressFrame(host ? "Starting the network..." : "Looking for trades on this network...");
        std::string err;
        tradeSession = host ? db::trade::Session::host("Switch", room, err)
                            : db::trade::Session::browse("Switch", err);
        if (!tradeSession)
        {
            state = State::BoxView;
            showMessage("Can't trade: " + err, true);
            return;
        }
        appletSetAutoSleepDisabled(true); // sleeping would drop the connection mid-trade
        // What's received goes where my offer comes from (one slot, or my box slot by slot).
        tradeSession->setAcceptCheck(
            [this](const db::trade::Offer& incoming, std::string& why)
            { return !tradeRef || storage->canReceive(*tradeRef, tradeBox, incoming, why); });
        // Prefill the address with this system's network (the host is usually on it).
        const std::string mine = tradeSession->localIp();
        int a = 0, b = 0, c = 0, d = 0;
        if (std::sscanf(mine.c_str(), "%d.%d.%d.%d", &a, &b, &c, &d) == 4)
        {
            ipOctets = {a, b, c, 2};
        }
        ipField = 3;
        state   = State::TradeWait;
    }

    // `message` is taken by value: callers pass the session's own end reason, which is
    // destroyed by tradeSession.reset() below.
    void App::leaveTrade(std::string message, bool error)
    {
        if (tradeSession)
        {
            tradeSession->leave();
            tradeSession.reset();
        }
        db::net::stop();
        setHomeBlocked(false);
        appletSetAutoSleepDisabled(false);
        tradeRef.reset();
        tradeBox = false;
        shownMine.reset();
        shownTheirs.reset();
        describeOffer(std::nullopt, mineInfo, mineIcons);
        describeOffer(std::nullopt, theirsInfo, theirsIcons);
        invalidate();
        if (state == State::Message && !message.empty())
        {
            this->message += "\n\n" + message;
            messageError  = messageError || error;
            messageReturn = State::BoxView;
            return;
        }
        state = State::BoxView;
        if (!message.empty())
        {
            showMessage(message, error);
        }
    }

    std::optional<std::string> App::askText(
        const std::string& initial, const char* header, const char* guide, int maxChars)
    {
        keyboardFailed = false;
        SwkbdConfig kbd;
        if (R_FAILED(swkbdCreate(&kbd, 0)))
        {
            keyboardFailed = true;
            return std::nullopt;
        }
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetHeaderText(&kbd, header);
        swkbdConfigSetGuideText(&kbd, guide);
        swkbdConfigSetInitialText(&kbd, initial.c_str());
        swkbdConfigSetStringLenMax(&kbd, (u32)maxChars);
        char out[128] = {};
        const Result rc = swkbdShow(&kbd, out, sizeof(out));
        swkbdClose(&kbd);
        if (tradeSession)
        {
            tradeSession->touch(); // the keyboard blocks the main loop while it is open
        }
        if (R_FAILED(rc))
        {
            // libnx reports Cancel as LibAppletBadExit; anything else means the keyboard
            // couldn't run at all.
            keyboardFailed = !(R_MODULE(rc) == Module_Libnx &&
                               R_DESCRIPTION(rc) == LibnxError_LibAppletBadExit);
            return std::nullopt;
        }
        return std::string(out);
    }

    db::trade::Offer App::currentOffer() const
    {
        db::trade::Offer o;
        if (!tradeRef)
        {
            return o;
        }
        if (tradeBox)
        {
            const db::Box& b = storage->box(tradeRef->pane, tradeRef->box);
            o.assign(b.slots.begin(), b.slots.end());
        }
        else
        {
            o.push_back(storage->at(*tradeRef));
        }
        return o;
    }

    bool App::offerIntact() const
    {
        const auto& mine = tradeSession->myOffer();
        return tradeRef && mine && db::trade::sameOffer(*mine, currentOffer());
    }

    void App::offerHere(bool wholeBox)
    {
        std::string why;
        const SlotRef here = cursorRef();
        if (tradeSession->locked())
        {
            setStatus("Locked in - waiting for your partner", col::DIM);
            return;
        }
        if (storage->paneReadOnly(here.pane, &why))
        {
            setStatus("Can't trade from here: " + why, col::WARN);
            return;
        }
        if (!readyForPartner(wholeBox))
        {
            return; // asked to convert down for a 3DS first (or showed why it can't)
        }
        // tradeRef / tradeBox must always describe the live offer: set them for the accept
        // check during the offer; if it fails, the previous offer is still live, so put them
        // back.
        const std::optional<SlotRef> prevRef = tradeRef;
        const bool prevBox                   = tradeBox;
        tradeRef                             = here;
        tradeBox                             = wholeBox;
        const db::trade::Offer o             = currentOffer();
        const bool ok = wholeBox ? tradeSession->offerBox(o, why) : tradeSession->offer(o[0], why);
        if (!ok)
        {
            tradeRef = prevRef;
            tradeBox = prevBox;
            setStatus(why, col::WARN);
            return;
        }
        if (wholeBox)
        {
            setStatus("Offered this box (" + std::to_string(db::trade::pokemonCount(o)) +
                          " Pokemon). Slots match by position. Press Y when ready.",
                col::GOOD);
        }
        else
        {
            setStatus(o[0].empty() ? "This empty slot will receive. Press Y when your partner "
                                     "has offered a Pokemon."
                                   : "Offered. Press Y when you're happy with the trade.",
                col::GOOD);
        }
    }

    void App::pumpTrade()
    {
        tradeSession->update();
        using Phase = db::trade::Session::Phase;

        if (tradeSession->phase() == Phase::Committed)
        {
            applyTrade();
            return;
        }
        if (tradeSession->phase() == Phase::Ended)
        {
            leaveTrade(tradeSession->endReason(), true);
            return;
        }
        // Once locked, leaving for HOME would stall the commit; B (asks first) is the way out.
        setHomeBlocked(tradeSession->locked());
        if (!tradeSession->myOffer())
        {
            tradeRef.reset();
            tradeBox = false;
        }
        // Backstop: a live offer must always match what is in its slot(s).
        if (tradeSession->myOffer() && !tradeSession->locked() && !offerIntact())
        {
            tradeSession->withdraw();
            tradeRef.reset();
            tradeBox = false;
            setStatus("Offer withdrawn: it no longer matched its slots", col::WARN);
        }
        if (tradeSession->phase() == Phase::Trading &&
            (state == State::TradeWait || state == State::TradeIp))
        {
            state = State::Trade;
            setStatus("Connected to " + tradeSession->partnerName() +
                          ". Pick a Pokemon and press A to offer it.",
                col::GOOD);
        }
        refreshTradeInfo();
    }

    void App::refreshTradeInfo()
    {
        if (!sameOffer(shownMine, tradeSession->myOffer()))
        {
            shownMine = tradeSession->myOffer();
            describeOffer(shownMine, mineInfo, mineIcons);
        }
        if (!sameOffer(shownTheirs, tradeSession->partnerOffer()))
        {
            shownTheirs = tradeSession->partnerOffer();
            describeOffer(shownTheirs, theirsInfo, theirsIcons);
        }
    }

    void App::applyTrade()
    {
        const std::optional<db::trade::Offer> outgoing = tradeSession->myOffer();
        const std::optional<db::trade::Offer> incoming = tradeSession->partnerOffer();
        const std::string log                          = tradeSession->tradeLogPath();
        const std::string partner                      = tradeSession->partnerName();
        if (state == State::Menu)
        {
            state = State::Trade;
        }

        std::string why;
        bool ok = tradeRef && outgoing && incoming && outgoing->size() == incoming->size();
        if (ok && tradeBox)
        {
            ok = storage->tradeReplaceBox(
                tradeRef->pane, tradeRef->box, *outgoing, *incoming, why);
        }
        else if (ok)
        {
            ok = storage->tradeReplace(*tradeRef, outgoing->front(), incoming->front(), why);
        }
        tradeSession->completeCommit();
        tradeRef.reset();
        tradeBox = false;
        invalidate();
        if (!ok)
        {
            showMessage("The trade couldn't be applied here: " + why +
                            "\nEvery Pokemon involved was saved to " + log,
                true);
            return;
        }
        const int sent = db::trade::pokemonCount(*outgoing);
        const int got  = db::trade::pokemonCount(*incoming);

        // Like an in-game trade, a completed trade is saved right away. Warn the partner
        // first, and restart the heartbeat after, so the pause isn't taken for a dropout.
        std::string err;
        const State keep = state;
        tradeSession->announceLongPause();
        const bool saved = saveBank(err);
        tradeSession->touch();
        state = keep;
        if (saved)
        {
            const auto n = [](int k) { return std::to_string(k) + " Pokemon"; };
            std::string what = sent && got ? "Traded " + n(sent) + " for " + n(got) + " with "
                               : sent      ? "Sent " + n(sent) + " to "
                                           : "Received " + n(got) + " from ";
            setStatus(what + partner + " - saved!", col::GOOD);
        }
        else
        {
            showMessage("Traded, but saving failed: " + err +
                            "\nWhat you received is in your box (unsaved), and every Pokemon "
                            "involved is in " + log + ". Use + > Save to try again.",
                true);
        }
    }

    void App::inputTradeWait()
    {
        const uint32_t down = input.down(), rep = input.repeat();
        if (down & K_B)
        {
            leaveTrade("", false);
            return;
        }
        if (tradeSession->role() != db::trade::Session::Role::Guest ||
            tradeSession->phase() != db::trade::Session::Phase::Waiting)
        {
            return;
        }
        const auto& peers = tradeSession->peers();
        const int n       = (int)peers.size();
        if (n > 0)
        {
            peerCursor = std::clamp(peerCursor, 0, n - 1);
            if (rep & K_DOWN) peerCursor = (peerCursor + 1) % n;
            if (rep & K_UP) peerCursor = (peerCursor + n - 1) % n;
        }
        if ((down & K_A) && n > 0)
        {
            std::string err;
            if (!tradeSession->join(peers[peerCursor].ip, err))
            {
                showMessage("Can't connect: " + err, true);
            }
        }
        if (down & K_Y)
        {
            state = State::TradeIp;
        }
    }

    void App::inputTradeIp()
    {
        const uint32_t down = input.down(), rep = input.repeat();
        if (down & K_B)
        {
            state = State::TradeWait;
            return;
        }
        if (rep & K_LEFT) ipField = (ipField + 3) % 4;
        if (rep & K_RIGHT) ipField = (ipField + 1) % 4;
        int& v = ipOctets[ipField];
        if (rep & K_UP) v = (v + 1) % 256;
        if (rep & K_DOWN) v = (v + 255) % 256;
        if (rep & K_R) v = (v + 10) % 256;
        if (rep & K_L) v = (v + 246) % 256;
        if (down & K_A)
        {
            std::string err;
            state = State::TradeWait; // shows "connecting" while the session works
            if (!tradeSession->join(ipText(ipOctets), err))
            {
                showMessage("Can't connect: " + err, true);
            }
        }
    }

    void App::inputTrade()
    {
        const uint32_t down = input.down();
        moveCursor(input.repeat());
        if (const Touch& t = input.touch(); t.began)
        {
            if (const int s = slotAt(t.x, t.y); s >= 0)
            {
                cursor       = s;
                summaryValid = false;
            }
        }

        if (down & K_A) offerHere(false); // this slot: a Pokemon, or empty to receive
        if (down & K_X) offerHere(true);  // this whole box, slot by slot
        if (down & K_Y)
        {
            std::string why;
            if (!offerIntact())
            {
                setStatus("Make an offer first: A for one slot, X for the whole box", col::WARN);
            }
            else if (tradeSession->confirm(why))
            {
                setStatus("Confirmed - waiting for " + tradeSession->partnerName(), col::SELECT);
            }
            else
            {
                setStatus(why, col::WARN);
            }
        }
        if (down & K_B)
        {
            if (tradeSession->locked())
            {
                menu.clear();
                menuNote.clear();
                menu.push_back({"Keep waiting", col::TEXT, Act::KeepWaiting});
                menu.push_back({"Leave the trade", col::WARN, Act::ForceLeave});
                menuTitle  = "Leave while locked in?";
                menuCursor = 0;
                state      = State::Menu;
            }
            else if (tradeSession->myOffer())
            {
                tradeSession->withdraw();
                tradeRef.reset();
                tradeBox = false;
                setStatus("Offer withdrawn", col::DIM);
            }
            else
            {
                leaveTrade("You left the trade.", false);
            }
        }
        if (down & K_MINUS)
        {
            helpReturn = State::Trade;
            state      = State::Help;
        }
    }

    // =====================================================================================
    // Render
    // =====================================================================================

    std::vector<std::string> App::wrap(const std::string& text, int size, int maxW)
    {
        std::vector<std::string> lines;
        size_t start = 0;
        while (start <= text.size())
        {
            const size_t nl = text.find('\n', start);
            const std::string para =
                text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
            std::string line;
            size_t i = 0;
            while (i <= para.size())
            {
                size_t sp = para.find(' ', i);
                if (sp == std::string::npos) sp = para.size();
                const std::string word = para.substr(i, sp - i);
                const std::string trial = line.empty() ? word : line + " " + word;
                if (!line.empty() && gfx.textWidth(size, trial) > maxW)
                {
                    lines.push_back(line);
                    line = word;
                }
                else
                {
                    line = trial;
                }
                i = sp + 1;
            }
            lines.push_back(line);
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
        return lines;
    }

    void App::panel(int x, int y, int w, int h, const std::string& title)
    {
        gfx.rect(x + 6, y + 6, w, h, col::SHADOW);
        gfx.rect(x, y, w, h, col::PANEL);
        if (!title.empty())
        {
            gfx.rect(x, y, w, 44, col::BANK_HDR);
            gfx.text(x + 16, y + 7, 24, col::TEXT, title, Align::Left, w - 32, true);
        }
    }

    void App::render()
    {
        refreshCaches();
        gfx.begin();
        renderHeader();
        renderGrid();
        using Phase = db::trade::Session::Phase;
        if (state == State::TradeIp)
        {
            renderTradeIp();
        }
        else if (tradeSession && tradeSession->phase() == Phase::Trading)
        {
            renderTradePanel();
        }
        else if (tradeSession)
        {
            renderTradeWait(); // waiting / connecting, also under a message
        }
        else
        {
            panel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, "");
            renderSummary(summary, PANEL_X, PANEL_Y, PANEL_W, PANEL_H);
        }
        renderFooter();

        if (state == State::Menu) renderMenu();
        if (state == State::Help) renderHelp();
        if (state == State::Credits) renderCredits();
        if (state == State::Message) renderMessage();
        gfx.end();
    }

    void App::renderHeader()
    {
        gfx.rect(GRID_X, HDR_Y, GRID_W, HDR_H, col::BANK_HDR);
        gfx.rect(GRID_X, HDR_Y, ARROW_W, HDR_H, col::TRAY);
        gfx.rect(GRID_X + GRID_W - ARROW_W, HDR_Y, ARROW_W, HDR_H, col::TRAY);
        gfx.text(GRID_X + ARROW_W / 2, HDR_Y + 8, 30, col::TEXT, "<", Align::Center, 0, true);
        gfx.text(GRID_X + GRID_W - ARROW_W / 2, HDR_Y + 8, 30, col::TEXT, ">", Align::Center, 0,
            true);
        const db::Box& b = bank.box(boxIdx);
        gfx.text(GRID_X + GRID_W / 2, HDR_Y + 9, 28, col::TEXT, b.name, Align::Center,
            GRID_W - 2 * ARROW_W - 120, true);
        gfx.text(GRID_X + GRID_W - ARROW_W - 12, HDR_Y + 16, 20, col::DIM,
            std::to_string(boxIdx + 1) + "/" + std::to_string(bank.boxCount()), Align::Right);
        gfx.text(GRID_X + ARROW_W + 12, HDR_Y + 16, 20, col::DIM,
            bank.dirty() ? "Unsaved" : "Bank", Align::Left);
    }

    void App::renderGrid()
    {
        gfx.rect(GRID_X - 12, GRID_Y - 12, GRID_W + 24, GRID_H + 24, col::TRAY);
        const bool trading = tradeSession && state != State::TradeWait && state != State::TradeIp;
        for (int i = 0; i < BOX_SLOTS; i++)
        {
            const int x = GRID_X + (i % BOX_COLS) * (TILE_W + GAP);
            const int y = GRID_Y + (i / BOX_COLS) * (TILE_H + GAP);
            const db::ui::CellInfo& c = cells[i];
            const bool here           = i == cursor;
            Color tile = c.bad ? col::CELL_BAD : (c.present ? col::CELL_FULL : col::CELL);
            if (here) tile = col::CELL_HOVER;
            gfx.rect(x, y, TILE_W, TILE_H, tile);
            if (c.present)
            {
                gfx.rect(x, y, 6, TILE_H, col::GEN[(int)c.format]);
            }

            const bool isHeld = held && held->box == boxIdx && held->slot == i;
            const bool offered = trading && tradeRef && tradeRef->box == boxIdx &&
                                 (tradeBox || tradeRef->slot == i);
            const int lift     = here && c.present && !held ? 6 : 0;
            if (c.iconKey != db::ui::ICON_NONE)
            {
                if (lift)
                {
                    gfx.rect(x + (TILE_W - ICON_W) / 2 + 8, y + TILE_H - 16, ICON_W - 16, 8,
                        col::SHADOW);
                }
                gfx.icon(c.iconKey, x + (TILE_W - ICON_W) / 2, y + (TILE_H - ICON_H) / 2 - lift,
                    ICON_W, ICON_H, isHeld ? 90 : 255);
            }
            if (c.present && c.level > 0)
            {
                gfx.text(x + TILE_W - 6, y + TILE_H - 24, 18, col::TEXT,
                    c.egg ? "Egg" : "Lv " + std::to_string(c.level), Align::Right);
            }
            if (c.shiny)
            {
                gfx.text(x + 10, y + 2, 22, col::SHINY, "*", Align::Left, 0, true);
            }
            if (offered)
            {
                gfx.frame(x - 4, y - 4, TILE_W + 8, TILE_H + 8, 4, col::SELECT);
            }
            if (here)
            {
                gfx.frame(x - 4, y - 4, TILE_W + 8, TILE_H + 8, 4, held ? col::HOLD : col::CURSOR);
            }
        }
        if (held)
        {
            // The carried Pokemon floats over the cursor.
            const int x = GRID_X + (cursor % BOX_COLS) * (TILE_W + GAP);
            const int y = GRID_Y + (cursor / BOX_COLS) * (TILE_H + GAP);
            gfx.icon(heldIcon, x + (TILE_W - ICON_W) / 2 + 14, y - ICON_H / 2, ICON_W, ICON_H);
        }
    }

    void App::renderSummary(const db::ui::Summary& s, int x, int y, int w, int h)
    {
        if (!s.present)
        {
            gfx.text(x + w / 2, y + h / 2 - 16, 24, col::DIM, "Empty slot", Align::Center);
            return;
        }
        gfx.rect(x + 16, y + 16, 128 + 16, 112 + 16, col::TRAY);
        gfx.icon(s.iconKey, x + 24, y + 24, 128, 112);
        gfx.text(x + 176, y + 24, 28, col::TEXT, s.title, Align::Left, w - 196, true);
        int ly = y + 66;
        for (size_t i = 0; i < s.left.size() && i < 3; i++)
        {
            gfx.text(x + 176, ly, 20, col::DIM, s.left[i], Align::Left, w - 196);
            ly += 26;
        }
        int ty = y + 160;
        for (size_t i = 3; i < s.left.size(); i++)
        {
            gfx.text(x + 20, ty, 20, col::TEXT, s.left[i], Align::Left, w - 40);
            ty += 26;
        }
        if (s.hasStats)
        {
            ty += 8;
            static const char* NAMES[6] = {"HP", "Atk", "Def", "SpA", "SpD", "Spe"};
            const int cw = (w - 120) / 6;
            for (int i = 0; i < 6; i++)
            {
                gfx.text(x + 120 + i * cw + cw / 2, ty, 18, col::DIM, NAMES[i], Align::Center);
                gfx.text(x + 120 + i * cw + cw / 2, ty + 24, 20, col::TEXT, std::to_string(s.iv[i]),
                    Align::Center);
                gfx.text(x + 120 + i * cw + cw / 2, ty + 50, 20, col::TEXT, std::to_string(s.ev[i]),
                    Align::Center);
            }
            gfx.text(x + 20, ty + 24, 20, col::DIM, s.ivLabel);
            gfx.text(x + 20, ty + 50, 20, col::DIM, s.evLabel);
            ty += 84;
        }
        for (int i = 0; i < 4; i++)
        {
            if (s.moves[i].empty()) continue;
            gfx.rect(x + 20 + (i % 2) * ((w - 50) / 2 + 10), ty + (i / 2) * 40, (w - 50) / 2, 34,
                col::TRAY);
            gfx.text(x + 30 + (i % 2) * ((w - 50) / 2 + 10), ty + 4 + (i / 2) * 40, 20, col::TEXT,
                s.moves[i], Align::Left, (w - 50) / 2 - 20);
        }
    }

    void App::renderOffer(const std::string& heading, const std::optional<db::trade::Offer>& offer,
        const db::ui::Summary& s, const std::array<int, BOX_SLOTS>& icons, bool confirmed,
        bool mine, int x, int y, int w, int h, const std::string& problem)
    {
        gfx.rect(x, y, w, h, col::TRAY);
        std::string head = heading;
        if (offer && db::trade::isBox(*offer))
        {
            head += " - box, " + std::to_string(db::trade::pokemonCount(*offer)) + " Pokemon";
        }
        gfx.text(x + 14, y + 10, 22, col::DIM, head, Align::Left, w - 160);
        if (confirmed)
        {
            gfx.text(x + w - 14, y + 10, 22, col::GOOD, "Confirmed", Align::Right, 0, true);
        }
        if (offer && db::trade::isBox(*offer))
        {
            // The whole box as a mini grid; empty slots are where the other side's land.
            constexpr int IW = 36, IH = 31, PX = 40, PY = 33;
            const int gx = x + (w - (BOX_COLS * PX - 4)) / 2, gy = y + 42;
            for (int i = 0; i < BOX_SLOTS; i++)
            {
                const int cx = gx + (i % BOX_COLS) * PX, cy = gy + (i / BOX_COLS) * PY;
                gfx.rect(cx, cy, IW, IH, col::CELL);
                gfx.icon(icons[i], cx, cy, IW, IH);
            }
            if (!problem.empty())
            {
                gfx.text(x + 14, y + h - 30, 18, col::WARN, problem, Align::Left, w - 28);
            }
            return;
        }
        const bool single = offer && !offer->empty();
        const bool empty  = single && offer->front().empty();
        if (!offer)
        {
            gfx.text(x + w / 2, y + h / 2 - 8, 22, col::DIM, "Nothing chosen yet", Align::Center);
        }
        else if (empty)
        {
            // A transfer: this side sends nothing and receives into an empty slot.
            gfx.text(x + w / 2, y + h / 2 - 26, 24, col::SELECT,
                mine ? "Receiving into an empty slot" : "Will receive (transfer)", Align::Center,
                w - 28, true);
            gfx.text(x + w / 2, y + h / 2 + 8, 20, col::DIM,
                mine ? "Nothing is sent from your side" : "Offer a Pokemon to send it to them",
                Align::Center, w - 28);
        }
        if (!single || empty || !s.present)
        {
            if (!problem.empty())
            {
                gfx.text(x + 14, y + h - 32, 20, col::WARN, problem, Align::Left, w - 28);
            }
            return;
        }
        gfx.icon(s.iconKey, x + 14, y + 44, 96, 84);
        gfx.text(x + 124, y + 48, 26, col::TEXT, s.title, Align::Left, w - 140, true);
        int ly = y + 84;
        for (size_t i = 0; i < s.left.size() && i < 3; i++)
        {
            gfx.text(x + 124, ly, 18, col::DIM, s.left[i], Align::Left, w - 140);
            ly += 22;
        }
        if (!problem.empty())
        {
            gfx.text(x + 14, y + h - 32, 20, col::WARN, problem, Align::Left, w - 28);
        }
    }

    void App::renderTradePanel()
    {
        const std::string partner = tradeSession->partnerName();
        const auto& mine          = tradeSession->myOffer();
        const auto& theirs        = tradeSession->partnerOffer();
        // Only one side sending anything = a transfer.
        const int sent      = mine ? db::trade::pokemonCount(*mine) : 0;
        const int got       = theirs ? db::trade::pokemonCount(*theirs) : 0;
        const bool transfer = mine && theirs && ((sent == 0) != (got == 0));
        panel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H,
            (transfer ? "Transfer with " : "Trading with ") + partner);
        const int x = PANEL_X + 16, w = PANEL_W - 32, h = 228;
        renderOffer("You", mine, mineInfo, mineIcons, tradeSession->myConfirmed(), true, x,
            PANEL_Y + 60, w, h, "");
        // Shown even with no offer: a rejected offer is cleared but keeps its reason.
        const std::string problem =
            tradeSession->partnerOfferOk() ? "" : tradeSession->partnerOfferProblem();
        renderOffer(partner, theirs, theirsInfo, theirsIcons, tradeSession->partnerConfirmed(),
            false, x, PANEL_Y + 60 + h + 14, w, h, problem);
        if (tradeSession->locked())
        {
            gfx.text(PANEL_X + PANEL_W / 2, PANEL_Y + PANEL_H - 40, 20, col::SELECT,
                "Locked in - finishing the trade...", Align::Center);
        }
    }

    void App::renderTradeWait()
    {
        const bool host = tradeSession->role() == db::trade::Session::Role::Host;
        panel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, host ? "Hosting a trade" : "Join a trade");
        const int x = PANEL_X + 20, w = PANEL_W - 40;
        int y       = PANEL_Y + 64;
        const std::string ip = tradeSession->localIp();
        if (tradeSession->phase() == db::trade::Session::Phase::Connecting)
        {
            gfx.text(x, y, 24, col::TEXT, "Connecting...", Align::Left, w);
            gfx.text(x, y + 40, 20, col::DIM, "B: cancel", Align::Left, w);
            return;
        }
        if (host)
        {
            gfx.text(x, y, 20, col::DIM, "Room", Align::Left, w);
            gfx.text(x, y + 26, 30, col::TEXT, tradeSession->roomName(), Align::Left, w, true);
            y += 84;
            for (const auto& line :
                wrap("Waiting for a partner on this network. On the other system, choose "
                     "Trade: join and pick this room, or type this address:",
                    22, w))
            {
                gfx.text(x, y, 22, col::TEXT, line);
                y += 30;
            }
            y += 16;
            gfx.text(PANEL_X + PANEL_W / 2, y, 40, col::CURSOR, ip.empty() ? "(no network)" : ip,
                Align::Center, 0, true);
            y += 80;
            gfx.text(x, y, 20, col::DIM, "B: cancel", Align::Left, w);
            return;
        }
        gfx.text(x, y, 22, col::TEXT, "Trade rooms on this network:", Align::Left, w);
        y += 40;
        const auto& peers = tradeSession->peers();
        if (peers.empty())
        {
            gfx.text(x, y, 22, col::DIM, "Looking...", Align::Left, w);
            y += 36;
        }
        for (int i = 0; i < (int)peers.size() && i < 8; i++)
        {
            const bool sel = i == peerCursor;
            gfx.rect(x, y, w, 40, sel ? col::CELL_HOVER : col::TRAY);
            gfx.text(x + 12, y + 6, 22, col::TEXT,
                (peers[i].name.empty() ? std::string("?") : peers[i].name) + "   " + peers[i].ip,
                Align::Left, w - 24);
            y += 46;
        }
        y = PANEL_Y + PANEL_H - 130;
        for (const auto& line :
            wrap("Not listed? Some networks (and emulators) don't pass the discovery "
                 "broadcast. Press Y and type the host's address instead.",
                20, w))
        {
            gfx.text(x, y, 20, col::DIM, line);
            y += 26;
        }
        gfx.text(x, PANEL_Y + PANEL_H - 40, 20, col::DIM, "A: join   Y: type address   B: cancel",
            Align::Left, w);
    }

    void App::renderTradeIp()
    {
        panel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, "Host's address");
        const int x = PANEL_X + 20, w = PANEL_W - 40;
        gfx.text(x, PANEL_Y + 64, 22, col::TEXT, "Shown on the host's screen.", Align::Left, w);
        const int bw = 96, bx = PANEL_X + (PANEL_W - (4 * bw + 3 * 24)) / 2, by = PANEL_Y + 140;
        for (int i = 0; i < 4; i++)
        {
            const int fx = bx + i * (bw + 24);
            gfx.rect(fx, by, bw, 64, i == ipField ? col::CELL_HOVER : col::TRAY);
            if (i == ipField) gfx.frame(fx - 3, by - 3, bw + 6, 70, 3, col::CURSOR);
            gfx.text(fx + bw / 2, by + 12, 32, col::TEXT, std::to_string(ipOctets[i]),
                Align::Center, 0, true);
            if (i < 3) gfx.text(fx + bw + 12, by + 14, 32, col::DIM, ".", Align::Center);
        }
        int y = by + 110;
        for (const char* line : {"Left / Right: choose a number", "Up / Down: +1 / -1",
                 "L / R: -10 / +10", "A: connect      B: back"})
        {
            gfx.text(x, y, 22, col::DIM, line, Align::Left, w);
            y += 32;
        }
    }

    void App::renderFooter()
    {
        gfx.rect(0, FOOT_Y, SCREEN_W, SCREEN_H - FOOT_Y, col::TRAY);
        std::string hint;
        switch (state)
        {
            case State::Trade:
                hint = "A offer slot (empty = receive)   X offer whole box   Y confirm   B withdraw / leave";
                break;
            case State::TradeWait:
            case State::TradeIp:
                hint = "B back";
                break;
            default:
                hint = held ? "A place   B put back   L/R box"
                            : "A pick up   L/R box   + menu   - button guide";
        }
        const bool showStatus = !status.empty() && frame - statusFrame < STATUS_FRAMES;
        gfx.text(40, FOOT_Y + 14, 24, showStatus ? statusColor : col::DIM,
            showStatus ? status : hint, Align::Left, SCREEN_W - 80);
        gfx.text(40, FOOT_Y + 52, 18, col::DIM,
            "Devious Bank for Switch - bank and trading (no game saves yet)", Align::Left);
        const std::string ip = db::net::available() ? db::net::localIp() : "";
        if (!ip.empty())
        {
            gfx.text(SCREEN_W - 40, FOOT_Y + 52, 18, col::DIM, "This system: " + ip, Align::Right);
        }
    }

    void App::renderMenu()
    {
        gfx.rect(0, 0, SCREEN_W, SCREEN_H, col::OVERLAY);
        const int w = menuNote.empty() ? 600 : 860;
        // A warning / explanation above the choices.
        const std::vector<std::string> note =
            menuNote.empty() ? std::vector<std::string>{} : wrap(menuNote, 22, w - 48);
        const int noteH = note.empty() ? 0 : (int)note.size() * 30 + 14;
        const int n     = std::max(1, (int)menu.size());
        // Rows shrink to fit a long menu on screen.
        const int rowH = std::clamp((SCREEN_H - 120 - noteH) / n, 36, 52);
        const int h    = 70 + noteH + n * rowH;
        const int x = (SCREEN_W - w) / 2, y = std::max(10, (SCREEN_H - h) / 2);
        panel(x, y, w, h, menuTitle);
        int ny = y + 56;
        for (const auto& line : note)
        {
            gfx.text(x + 24, ny, 22, col::SHINY, line, Align::Left, w - 48);
            ny += 30;
        }
        for (int i = 0; i < (int)menu.size(); i++)
        {
            const int ry = y + 56 + noteH + i * rowH;
            if (i == menuCursor)
            {
                gfx.rect(x + 12, ry, w - 24, rowH - 6, col::CELL_HOVER);
                gfx.rect(x + 12, ry, 6, rowH - 6, col::CURSOR);
            }
            gfx.text(x + 32, ry + (rowH - 6 - 30) / 2, rowH >= 46 ? 24 : 22, menu[i].color,
                menu[i].label, Align::Left, w - 64);
        }
    }

    void App::renderMessage()
    {
        gfx.rect(0, 0, SCREEN_W, SCREEN_H, col::OVERLAY);
        const int w = 820;
        auto lines  = wrap(message, 24, w - 60);
        if (lines.size() > 14)
        {
            lines.resize(14);
            lines.back() += " ...";
        }
        const int h = 90 + (int)lines.size() * 32;
        const int x = (SCREEN_W - w) / 2, y = std::max(20, (SCREEN_H - h) / 2);
        gfx.rect(x - 3, y - 3, w + 6, h + 6, messageError ? col::WARN : col::GOOD);
        gfx.rect(x, y, w, h, col::PANEL);
        int ly = y + 24;
        for (const auto& line : lines)
        {
            gfx.text(x + 30, ly, 24, col::TEXT, line, Align::Left, w - 60);
            ly += 32;
        }
        gfx.text(x + w / 2, ly + 14, 22, col::DIM, "A: OK", Align::Center);
    }

    void App::renderHelp()
    {
        gfx.rect(0, 0, SCREEN_W, SCREEN_H, col::OVERLAY);
        const int w = 900, h = 560, x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
        panel(x, y, w, h, "Button guide");
        static const char* ROWS[][2] = {
            {"D-pad / left stick", "Move around the box"},
            {"A", "Pick up a Pokemon / place it (swaps with one already there)"},
            {"B", "Put back what you're holding"},
            {"L / R  (ZL / ZR)", "Previous / next box"},
            {"Touch", "Tap a Pokemon to pick it up, tap a slot to place it"},
            {"+", "Menu: save, trade, convert to PK9, export, trainer, exit"},
            {"-", "This guide"},
            {"Trading", "A offer a slot (empty = receive), X the whole box; Y confirm; B leave"},
        };
        int ry = y + 70;
        for (const auto& r : ROWS)
        {
            gfx.text(x + 30, ry, 22, col::CURSOR, r[0], Align::Left, 230, true);
            gfx.text(x + 280, ry, 22, col::TEXT, r[1], Align::Left, w - 310);
            ry += 44;
        }
        gfx.text(x + 30, ry + 10, 20, col::DIM,
            "The bank is stored in sdmc:/switch/DB/bank.dbk - the same format as the 3DS app.",
            Align::Left, w - 60);
        gfx.text(x + w / 2, y + h - 40, 20, col::DIM, "A / B: close", Align::Center);
    }

    void App::renderCredits()
    {
        gfx.rect(0, 0, SCREEN_W, SCREEN_H, col::OVERLAY);
        const int w = 960, h = 640, x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;
        panel(x, y, w, h, "Credits");
        // Required by the GPLv3 additional terms 7b/7c of PKSM-Core and PKHeX: keep the
        // authors' attributions and don't present this as their software.
        static const char* LINES[] = {
            "Devious Bank - GPLv3 - not affiliated with FlagBrew or Nintendo",
            "PKSM-Core (modified build config, unmodified sources)",
            "  (C) 2016-2022 Bernardo Giordano, Admiral Fish, piepie62 - github.com/FlagBrew/PKSM-Core",
            "  Thanks: BernardoGiordano, Admiral-Fish, piepie62, kwsch, SciresM, Epicpkmn11",
            "memecrypto - SciresM (FlagBrew fork)",
            "PKHeX - kwsch: format research and box sprites",
            "Noto Sans - The Noto Project Authors (SIL Open Font License 1.1)",
            "libnx (ISC) - switchbrew; SDL2, SDL2_image, SDL2_ttf (zlib) - Sam Lantinga et al.",
            "Portions of this software are copyright (C) 2024 The FreeType Project (freetype.org)",
            "Based in part on the work of the Independent JPEG Group (libjpeg-turbo)",
            "HarfBuzz (MIT), libpng, zlib, libwebp, bzip2, Mesa - full list in CREDITS.md",
            "",
            "Pokemon and all related names are trademarks of",
            "Nintendo, Game Freak and Creatures Inc.",
        };
        int ly = y + 66;
        for (const char* line : LINES)
        {
            gfx.text(x + 30, ly, 20, line[0] == ' ' ? col::DIM : col::TEXT, line, Align::Left,
                w - 60);
            ly += 36;
        }
        gfx.text(x + w / 2, y + h - 40, 20, col::DIM, "A / B: close", Align::Center);
    }
}
