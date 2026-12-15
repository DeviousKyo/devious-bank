// Devious Bank for Switch: the bank (same DVBK file format as the 3DS app) and local
// network trading with the 3DS app (same protocol, source/core/db_trade).
//
//   BoxView:  D-pad / left stick  move        A       pick up / place (swaps if occupied)
//             L / R (ZL / ZR)     prev / next box     B   put back what you're holding
//             touch               tap a Pokemon to pick it up, tap a slot to place it
//             +  menu             -  button guide
//   Menu:     save, trade (host / join), self-test, button guide, credits, exit
//   TradeWait: host names the room, then waits; guest picks a room found on the network,
//              or Y types the host's address
//   Trade:    A offer the slot under the cursor - a Pokemon to trade or send, or an empty
//             slot to receive a transfer into. X offer the whole box (slots match by
//             position: send, receive or both at once). Y confirm, B withdraw / leave
//
// Game saves are not supported on Switch yet (Gen 8-9 come later with a new bank format).
#pragma once

#include "sw_gfx.hpp"
#include "sw_input.hpp"

#include "core/db_bank.hpp"
#include "core/db_convert.hpp"
#include "core/db_storage.hpp"
#include "core/db_summary.hpp"
#include "core/db_trade.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sw
{
    class App
    {
    public:
        bool init(std::string& err);
        void run();
        void fini(); // releases everything init() acquired; safe after a failed init()

    private:
        enum class State
        {
            BoxView,
            Menu,
            Message,
            Help,
            Credits,
            TradeWait, // hosting (waiting) or browsing for hosts
            TradeIp,   // guest typing the host's address
            Trade,     // connected: offer, confirm, receive
        };

        enum class Act
        {
            Save,
            TradeHost,
            TradeJoin,
            SelfTest,
            Help,
            Credits,
            SaveExit,
            ExitNoSave,
            Exit,
            Back,
            KeepWaiting, // locked trade: stay
            ForceLeave,  // locked trade: leave anyway
            ConvertPK9,     // menu: convert the Pokemon under the cursor (asks first)
            ConfirmConvert, // ...yes, convert it
            ConfirmDown,    // trading with a 3DS: yes, convert the offer down to PK7
            ExportFile,     // menu: write the Pokemon under the cursor to a .pkN file
            TrainerMenu,    // menu: the trainer profile conversions use
            TrainerName,
            TrainerGender,
            TrainerLanguage,
            TrainerSave,
        };

        struct MenuItem
        {
            std::string label;
            Color color;
            Act act;
        };

        // ---- actions
        void showMessage(const std::string& text, bool error);
        void setStatus(const std::string& text, Color c);
        void progressFrame(const std::string& text);
        void openMainMenu();
        void runMenu(Act a);
        bool saveBank(std::string& err);
        void runSelfTest();

        // ---- conversion and export (db_convert, db_originals)
        void openTrainerMenu();
        void openConvertConfirm();
        void doConvert();
        void doDownConvert();
        void exportHere();
        // Trading with a 3DS: anything newer than it can hold must be converted down first.
        // True if the offer can go ahead now; false if a question / message was shown.
        bool readyForPartner(bool wholeBox);

        // ---- boxes
        void inputBox();
        void moveCursor(uint32_t repeat);
        void pressA();
        void changeBox(int delta);
        [[nodiscard]] db::SlotRef cursorRef() const;
        [[nodiscard]] int slotAt(int x, int y) const; // -1 if not over a tile
        void invalidate();
        void refreshCaches();

        // ---- trading
        void startTrade(bool host);
        void leaveTrade(std::string message, bool error);
        void pumpTrade();
        void applyTrade();
        void refreshTradeInfo();
        void inputTradeWait();
        void inputTradeIp();
        void inputTrade();
        void setHomeBlocked(bool blocked);
        // What my offer's slot(s) hold right now (one slot, or the whole box).
        [[nodiscard]] db::trade::Offer currentOffer() const;
        [[nodiscard]] bool offerIntact() const;
        void offerHere(bool wholeBox);
        // The system keyboard. Empty optional if it was cancelled or couldn't open.
        [[nodiscard]] std::optional<std::string> askText(
            const std::string& initial, const char* header, const char* guide, int maxChars);

        // ---- render
        void render();
        void renderHeader();
        void renderGrid();
        void renderSummary(const db::ui::Summary& s, int x, int y, int w, int h);
        void renderOffer(const std::string& heading, const std::optional<db::trade::Offer>& offer,
            const db::ui::Summary& s, const std::array<int, db::BOX_SLOTS>& icons,
            bool confirmed, bool mine, int x, int y, int w, int h, const std::string& problem);
        void renderTradePanel();
        void renderTradeWait();
        void renderTradeIp();
        void renderFooter();
        void renderMenu();
        void renderMessage();
        void renderHelp();
        void renderCredits();
        void panel(int x, int y, int w, int h, const std::string& title);
        [[nodiscard]] std::vector<std::string> wrap(const std::string& text, int size, int maxW);

        Gfx gfx;
        Input input;
        db::Bank bank;
        std::unique_ptr<db::Storage> storage;

        State state         = State::BoxView;
        State messageReturn = State::BoxView;
        State helpReturn    = State::BoxView;
        std::string message;
        bool messageError = false;

        std::vector<MenuItem> menu;
        std::string menuTitle;
        std::string menuNote; // shown above the items (warnings); cleared by each menu
        int menuCursor = 0;

        // Conversion: the trainer profile, and what a confirmation applies to.
        db::convert::Trainer trainer;
        bool trainerSet = false;
        std::optional<db::SlotRef> pendingConvert; // ConvertPK9 waiting for a yes
        bool pendingDownBox = false;               // ConfirmDown: the whole box, or one slot

        int boxIdx = 0;
        int cursor = 0;
        std::optional<db::SlotRef> held;
        int heldIcon = db::ui::ICON_NONE;

        std::string status;
        Color statusColor = col::DIM;
        uint64_t statusFrame = 0;
        uint64_t frame       = 0;
        bool quit            = false;

        // Trade session (null when not trading), the slot my offer comes from, guest
        // browse cursor, the typed address, and display info for both offers.
        std::unique_ptr<db::trade::Session> tradeSession;
        std::optional<db::SlotRef> tradeRef; // where my offer comes from
        bool tradeBox = false;               // ...the whole box tradeRef->box
        int peerCursor = 0;
        std::array<int, 4> ipOctets{192, 168, 1, 2};
        int ipField = 3;
        std::optional<db::trade::Offer> shownMine, shownTheirs;
        db::ui::Summary mineInfo, theirsInfo; // single-slot offers
        std::array<int, db::BOX_SLOTS> mineIcons{}, theirsIcons{}; // box offers
        bool homeBlocked    = false;
        bool keyboardFailed = false; // askText(): the keyboard couldn't open (vs. cancelled)

        // Display caches.
        bool cellsValid = false;
        std::array<db::ui::CellInfo, db::BOX_SLOTS> cells;
        bool summaryValid = false;
        db::ui::Summary summary;

        bool romfsUp = false, i18nUp = false, gfxUp = false;
    };
}
