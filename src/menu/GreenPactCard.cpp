#include "PCH.h"
#include "MenuInternal.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

#include "FlickCompat.h"

namespace MenuDetail
{
    namespace
    {
        [[nodiscard]] std::string FormatCountdown(float a_seconds)
        {
            const int total = std::max(0, static_cast<int>(std::ceil(a_seconds)));
            const int mins = total / 60;
            const int secs = total % 60;
            return std::format("{}m {:02d}s", mins, secs);
        }

        [[nodiscard]] std::string FormatRelativeTime(std::int32_t a_secondsAgo)
        {
            if (a_secondsAgo < 5) {
                return "just now";
            }
            if (a_secondsAgo < 60) {
                return std::format("{}s ago", a_secondsAgo);
            }
            const int mins = a_secondsAgo / 60;
            if (mins < 60) {
                return std::format("{}m ago", mins);
            }
            return std::format("{}h {}m ago", mins / 60, mins % 60);
        }

        [[nodiscard]] std::string RulesSummaryLine(const Card& a_card, const GreenPact::LedgerSnapshot& a_ledger)
        {
            if (a_card.versatileActive) {
                return "Oath suspended by Versatile Trait: harvesting and plant food restrictions are inactive.";
            }
            if (!a_card.drawbacksOn) {
                return "Racial Drawbacks are off: harvesting and plant food restrictions are suspended.";
            }
            switch (a_ledger.mode) {
            case GreenPact::Mode::kOff:
                return "Mode: Off  |  Harvesting and forbidden food penalties are suspended.";
            case GreenPact::Mode::kPenaltyOnly:
                return "Mode: Allow with Penalty  |  Harvesting flora/timber or eating plant food breaks the oath for 90m.";
            default:
                if (a_ledger.penaltyOnBlocked) {
                    return "Mode: Block Harvesting (Penalty on Attempt)  |  Refused harvests and plant food break the oath for 90m.";
                }
                return "Mode: Block Harvesting (Safe Refusal)  |  Flora and woodcutting are locked; plant food breaks the oath for 90m.";
            }
        }

        struct OutcomeStyle
        {
            const char* label;
            Theme::StatusTone tone;
        };

        [[nodiscard]] OutcomeStyle StyleForOutcome(GreenPact::LogOutcome a_outcome)
        {
            switch (a_outcome) {
            case GreenPact::LogOutcome::kNourished:
                return { "NOURISHED", Theme::StatusTone::kGood };
            case GreenPact::LogOutcome::kBrokeOath:
                return { "BROKE OATH", Theme::StatusTone::kBad };
            case GreenPact::LogOutcome::kZeroedFood:
                return { "ZEROED (OATH BROKEN)", Theme::StatusTone::kWarn };
            case GreenPact::LogOutcome::kBlockedHarvest:
            default:
                return { "BLOCKED HARVEST", Theme::StatusTone::kSuppressed };
            }
        }
    }

    // Draw runs on FLICK's render thread and reads only the Bosmer ledger copy captured on the main thread.
    void DrawGreenPactLedger(const Card& a_card, const MenuChrome& a_chrome, float a_u)
    {
        const auto& ledger = a_card.greenPactLedger;
        if (!ledger.isBosmer) {
            return;
        }

        const float availW = FUCK::GetContentRegionAvail().x;
        if (availW <= 1.0f) {
            return;
        }

        const auto& theme = Theme::Current();
        const float padX = (a_chrome.themed ? 13.0f : 12.0f) * a_u;
        const float padY = (a_chrome.themed ? 10.0f : 9.0f) * a_u;
        const float gap = 6.0f * a_u;
        const float rounding = a_chrome.cardRounding * a_u;
        const float fullWrapW = std::max(40.0f * a_u, availW - padX * 2.0f);

        FUCK::Dummy(ImVec2(availW, 4.0f * a_u));

        const char* heading = theme.titleCaseLabels ? "Green Pact Ledger" : "GREEN PACT LEDGER";
        std::string statusPillText;
        Theme::StatusTone statusTone = Theme::StatusTone::kGood;
        switch (ledger.oathState) {
        case GreenPact::OathState::kBroken:
            statusPillText = std::format("{} | {}", FormatBadgeText("OATH BROKEN", theme.titleCaseLabels),
                                         FormatCountdown(ledger.remainingSeconds));
            statusTone = Theme::StatusTone::kBad;
            break;
        case GreenPact::OathState::kSuspended:
            statusPillText = FormatBadgeText("OATH SUSPENDED", theme.titleCaseLabels);
            statusTone = Theme::StatusTone::kSuppressed;
            break;
        case GreenPact::OathState::kKept:
        default:
            statusPillText = FormatBadgeText("OATH KEPT", theme.titleCaseLabels);
            statusTone = Theme::StatusTone::kGood;
            break;
        }
        const ImVec2 statusPillSize = MeasurePill(statusPillText.c_str(), theme.useFlickFont, a_u);

        ImFont* boldFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular);
        ImFont* bodyFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kMedium : FUCK::Font::kRegular);
        ImFont* lightFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kLight : FUCK::Font::kRegular);

        FUCK::PushFontScaled(boldFont, 0.52f);
        const ImVec2 headSize = FUCK::CalcTextSize(heading);
        const ImVec2 headOrigin = FUCK::GetCursorScreenPos();
        const bool pillInline = headSize.x + statusPillSize.x + 12.0f * a_u <= availW;
        const float headH = pillInline ? std::max(headSize.y, statusPillSize.y) : (headSize.y + 4.0f * a_u + statusPillSize.y);

        FUCK::SetCursorScreenPos(ImVec2(headOrigin.x, headOrigin.y + (pillInline ? (headH - headSize.y) * 0.5f : 0.0f)));
        FUCK::TextColored(a_chrome.textMuted, "%s", heading);
        FUCK::PopFont();

        if (pillInline) {
            DrawTonePill(ImVec2(headOrigin.x + availW - statusPillSize.x, headOrigin.y + (headH - statusPillSize.y) * 0.5f),
                         statusPillText.c_str(), statusTone, a_chrome, a_u);
        } else {
            DrawTonePill(ImVec2(headOrigin.x, headOrigin.y + headSize.y + 4.0f * a_u), statusPillText.c_str(),
                         statusTone, a_chrome, a_u);
        }

        FUCK::SetCursorScreenPos(ImVec2(headOrigin.x, headOrigin.y + headH));
        FUCK::Dummy(ImVec2(availW, 6.0f * a_u));

        const std::string rulesText = RulesSummaryLine(a_card, ledger);
        const bool showBrokenBanner = ledger.oathState == GreenPact::OathState::kBroken;
        const std::string brokenBanner =
            showBrokenBanner
                ? std::format("Broken by: {}  |  All food grants zero benefit for {}",
                              ledger.activeCauseLabel.empty() ? std::string("Active from saved game")
                                                              : ledger.activeCauseLabel,
                              FormatCountdown(ledger.remainingSeconds))
                : std::string();

        const char* historyHeader =
            theme.titleCaseLabels ? "Recent Diet & Pact History" : "RECENT DIET & PACT HISTORY";
        constexpr const char* EMPTY_TEXT = "No food consumed or pact events recorded this session.";

        FUCK::PushFontScaled(lightFont, 0.54f);
        const ImVec2 rulesSize = FUCK::CalcTextSize(rulesText.c_str(), nullptr, false, fullWrapW);
        const ImVec2 emptySize =
            ledger.recent.empty() ? FUCK::CalcTextSize(EMPTY_TEXT, nullptr, false, fullWrapW) : ImVec2{};
        FUCK::PopFont();

        const float bannerPadX = 9.0f * a_u;
        const float bannerPadY = 6.0f * a_u;
        ImVec2 bannerTextSize{};
        float bannerH = 0.0f;
        if (showBrokenBanner) {
            FUCK::PushFontScaled(bodyFont, 0.56f);
            bannerTextSize =
                FUCK::CalcTextSize(brokenBanner.c_str(), nullptr, false, std::max(40.0f * a_u, fullWrapW - bannerPadX * 2.0f));
            FUCK::PopFont();
            bannerH = bannerTextSize.y + bannerPadY * 2.0f;
        }

        FUCK::PushFontScaled(boldFont, 0.50f);
        const ImVec2 histHeadSize = FUCK::CalcTextSize(historyHeader);
        FUCK::PopFont();

        struct MeasuredRow
        {
            std::string leftText;
            std::string pillText;
            Theme::StatusTone tone;
            ImVec2 pillSize;
            ImVec2 leftSize;
            bool inlinePill{ true };
            float rowH{ 0.0f };
        };

        // Measure every wrapped text block and history row first so the outer frame can be drawn behind the text.
        std::vector<MeasuredRow> rows;
        rows.reserve(ledger.recent.size());
        const float rowGap = 5.0f * a_u;

        for (const auto& entry : ledger.recent) {
            MeasuredRow mr;
            const auto style = StyleForOutcome(entry.outcome);
            mr.tone = style.tone;
            mr.pillText = FormatBadgeText(style.label, theme.titleCaseLabels);
            if (entry.outcome == GreenPact::LogOutcome::kBrokeOath) {
                mr.pillText += " (90m)";
            }
            mr.pillSize = MeasurePill(mr.pillText.c_str(), theme.useFlickFont, a_u);
            mr.leftText = entry.repeatCount > 1
                              ? std::format("{} (x{})  |  {}", entry.itemName, entry.repeatCount,
                                            FormatRelativeTime(entry.secondsAgo))
                              : std::format("{}  |  {}", entry.itemName, FormatRelativeTime(entry.secondsAgo));
            mr.inlinePill = fullWrapW >= mr.pillSize.x + 120.0f * a_u;
            const float leftWrapW =
                mr.inlinePill ? std::max(40.0f * a_u, fullWrapW - mr.pillSize.x - 10.0f * a_u) : fullWrapW;
            FUCK::PushFontScaled(bodyFont, 0.55f);
            mr.leftSize = FUCK::CalcTextSize(mr.leftText.c_str(), nullptr, false, leftWrapW);
            FUCK::PopFont();
            mr.rowH = mr.inlinePill ? std::max(mr.leftSize.y, mr.pillSize.y) : (mr.leftSize.y + 3.0f * a_u + mr.pillSize.y);
            rows.push_back(std::move(mr));
        }

        float cardH = padY * 2.0f + rulesSize.y + gap + histHeadSize.y + gap;
        if (showBrokenBanner) {
            cardH += gap + bannerH;
        }
        if (rows.empty()) {
            cardH += emptySize.y;
        } else {
            for (std::size_t i = 0; i < rows.size(); ++i) {
                cardH += rows[i].rowH + (i > 0 ? rowGap : 0.0f);
            }
        }

        // PushTextWrapPos takes window-local coordinates while SetCursorScreenPos takes screen coordinates.
        const float localLeft = FUCK::GetCursorPos().x;
        const ImVec2 cardMin = FUCK::GetCursorScreenPos();
        const ImVec2 cardMax{ cardMin.x + availW, cardMin.y + cardH };
        DrawChromeRect(cardMin, cardMax, a_chrome.rowBg, a_chrome.rowBorder, rounding, 1.0f, a_chrome.themed);

        float curY = cardMin.y + padY;
        FUCK::PushFontScaled(lightFont, 0.54f);
        FUCK::PushTextWrapPos(localLeft + padX + fullWrapW);
        FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY));
        FUCK::TextColored(a_chrome.textMuted, "%s", rulesText.c_str());
        FUCK::PopTextWrapPos();
        FUCK::PopFont();
        curY += rulesSize.y;

        if (showBrokenBanner) {
            curY += gap;
            const ImVec2 bMin{ cardMin.x + padX, curY };
            const ImVec2 bMax{ cardMax.x - padX, curY + bannerH };
            const ImVec4 bFill{ theme.badEdge.x, theme.badEdge.y, theme.badEdge.z, theme.pillFillAlpha };
            const ImVec4 bEdge{ theme.badEdge.x, theme.badEdge.y, theme.badEdge.z, theme.pillEdgeAlpha };
            DrawChromeRect(bMin, bMax, bFill, bEdge, a_chrome.pillRounding * a_u, 1.0f, a_chrome.themed);

            FUCK::PushFontScaled(bodyFont, 0.56f);
            FUCK::PushTextWrapPos(localLeft + padX + fullWrapW - bannerPadX);
            FUCK::SetCursorScreenPos(ImVec2(bMin.x + bannerPadX, bMin.y + bannerPadY));
            FUCK::TextColored(theme.badInk, "%s", brokenBanner.c_str());
            FUCK::PopTextWrapPos();
            FUCK::PopFont();
            curY += bannerH;
        }

        curY += gap;
        FUCK::PushFontScaled(boldFont, 0.50f);
        FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY));
        FUCK::TextColored(a_chrome.textMuted, "%s", historyHeader);
        FUCK::PopFont();
        curY += histHeadSize.y + gap;

        if (rows.empty()) {
            FUCK::PushFontScaled(lightFont, 0.54f);
            FUCK::PushTextWrapPos(localLeft + padX + fullWrapW);
            FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY));
            FUCK::TextColored(a_chrome.textNote, "%s", EMPTY_TEXT);
            FUCK::PopTextWrapPos();
            FUCK::PopFont();
        } else {
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const auto& row = rows[i];
                const float leftWrapW =
                    row.inlinePill ? std::max(40.0f * a_u, fullWrapW - row.pillSize.x - 10.0f * a_u) : fullWrapW;

                FUCK::PushFontScaled(bodyFont, 0.55f);
                FUCK::PushTextWrapPos(localLeft + padX + leftWrapW);
                const float textY = row.inlinePill ? (curY + (row.rowH - row.leftSize.y) * 0.5f) : curY;
                FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, textY));
                FUCK::TextColored(a_chrome.textPrimary, "%s", row.leftText.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();

                if (row.inlinePill) {
                    DrawTonePill(
                        ImVec2(cardMax.x - padX - row.pillSize.x, curY + (row.rowH - row.pillSize.y) * 0.5f),
                        row.pillText.c_str(), row.tone, a_chrome, a_u);
                } else {
                    DrawTonePill(ImVec2(cardMin.x + padX, curY + row.leftSize.y + 3.0f * a_u), row.pillText.c_str(),
                                 row.tone, a_chrome, a_u);
                }
                curY += row.rowH + rowGap;
            }
        }

        FUCK::SetCursorScreenPos(ImVec2(cardMin.x, cardMax.y));
        FUCK::Dummy(ImVec2(availW, 8.0f * a_u));
    }
}
