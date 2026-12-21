#include "PCH.h"
#include "MenuInternal.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "FlickCompat.h"
#include "Hud.h"
#include "Racials.h"

namespace MenuDetail
{
    namespace
    {
        struct MenuChrome
        {
            bool themed{ false };
            ImVec4 cardBg{};
            ImVec4 rowBg{};
            ImVec4 cardBorder{};
            ImVec4 rowBorder{};
            ImVec4 barTrack{};
            ImVec4 textPrimary{};
            ImVec4 textMuted{};
            ImVec4 textNote{};
            float cardRounding{ 2.0f };
            float pillRounding{ 2.0f };
        };

        [[nodiscard]] MenuChrome ResolveChrome(const Theme::ThemeSnapshot& a_theme)
        {
            MenuChrome c;
            c.themed = a_theme.inheritFlickTheme && FlickCompat::HasV9();
            c.cardBg = a_theme.cardBg;
            c.rowBg = a_theme.rowBg;
            c.cardBorder = a_theme.cardBorder;
            c.rowBorder = a_theme.rowBorder;
            c.barTrack = a_theme.barTrack;
            c.textPrimary = a_theme.textPrimary;
            c.textMuted = a_theme.textMuted;
            c.textNote = a_theme.textNote;
            c.cardRounding = a_theme.cardRounding;
            c.pillRounding = c.themed ? std::min(a_theme.cardRounding, 3.0f) : a_theme.cardRounding;

            if (c.themed) {
                const ImVec4 winBg = FlickCompat::StyleColor(ImGuiCol_WindowBg, c.cardBg);
                if (winBg.w > 0.05f) c.cardBg = winBg;
                const ImVec4 widgetBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kWidgetBorder, c.cardBorder);
                if (widgetBorder.w > 0.05f) c.cardBorder = widgetBorder;
                const ImVec4 tabBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kTabBorder, c.rowBorder);
                if (tabBorder.w > 0.05f) c.rowBorder = tabBorder;
                const ImVec4 headerText = FlickCompat::ThemeColor(FUCK::ThemeColor::kHeaderText, c.textMuted);
                if (headerText.w > 0.05f) c.textMuted = headerText;
                const ImVec4 disabledText = FlickCompat::StyleColor(ImGuiCol_TextDisabled, c.textNote);
                if (disabledText.w > 0.05f) c.textNote = disabledText;
            }
            return c;
        }

        void DrawChromeRect(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_fill, const ImVec4& a_border,
                            float a_rounding, float a_thickness, bool a_themed)
        {
            if (a_themed) {
                FlickCompat::DrawThemedRectFilled(a_min, a_max, a_fill, a_rounding);
                FlickCompat::DrawThemedRect(a_min, a_max, a_border, a_rounding, a_thickness);
                return;
            }
            FUCK::DrawRectFilled(a_min, a_max, a_fill, a_rounding);
            FUCK::DrawRect(a_min, a_max, a_border, a_rounding, a_thickness);
        }

        // Convert forced ALL-CAPS badge copy into clean Title Case when Vel'dun typography is active, preserving short tokens
        [[nodiscard]] std::string FormatBadgeText(std::string_view a_text, bool a_titleCase)
        {
            if (!a_titleCase) {
                return std::string(a_text);
            }
            std::string out;
            out.reserve(a_text.size());
            bool wordStart = true;
            for (std::size_t i = 0; i < a_text.size(); ++i) {
                const unsigned char ch = static_cast<unsigned char>(a_text[i]);
                if (std::isalpha(ch)) {
                    const bool slashAcronym = (i + 1 < a_text.size() && a_text[i + 1] == '/') ||
                                              (i > 0 && a_text[i - 1] == '/');
                    const bool tierCode =
                        wordStart && ch == 'T' && i + 1 < a_text.size() && std::isdigit(static_cast<unsigned char>(a_text[i + 1]));
                    if (slashAcronym || tierCode || wordStart) {
                        out.push_back(static_cast<char>(std::toupper(ch)));
                    } else {
                        out.push_back(static_cast<char>(std::tolower(ch)));
                    }
                    wordStart = false;
                } else {
                    out.push_back(static_cast<char>(ch));
                    wordStart = (ch != '\'');
                }
            }
            return out;
        }

        // Status and badge pills share one compact font size so inline and stacked rows line up cleanly
        [[nodiscard]] ImVec2 MeasurePill(const char* a_text, bool a_useFlickFont, float a_u)
        {
            FUCK::PushFontScaled(FlickCompat::Font(a_useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular), 0.48f);
            const ImVec2 ts = FUCK::CalcTextSize(a_text);
            FUCK::PopFont();
            return { ts.x + 14.0f * a_u, ts.y + 6.0f * a_u };
        }

        void DrawPill(const ImVec2& a_pos, const char* a_text, const ImVec4& a_ink, const ImVec4& a_edge,
                      const MenuChrome& a_chrome, float a_u)
        {
            const auto& theme = Theme::Current();
            const ImVec2 size = MeasurePill(a_text, theme.useFlickFont, a_u);
            const ImVec2 max{ a_pos.x + size.x, a_pos.y + size.y };
            const float rounding = a_chrome.pillRounding * a_u;

            DrawChromeRect(a_pos, max, ImVec4(a_edge.x, a_edge.y, a_edge.z, theme.pillFillAlpha),
                           ImVec4(a_edge.x, a_edge.y, a_edge.z, theme.pillEdgeAlpha), rounding, 1.0f, a_chrome.themed);

            FUCK::PushFontScaled(FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular),
                                 0.48f);
            FUCK::SetCursorScreenPos(ImVec2(a_pos.x + 7.0f * a_u, a_pos.y + 3.0f * a_u));
            FUCK::TextColored(a_ink, "%s", a_text);
            FUCK::PopFont();
        }

        void DrawTonePill(const ImVec2& a_pos, const char* a_text, Theme::StatusTone a_tone, const MenuChrome& a_chrome,
                          float a_u)
        {
            const auto& theme = Theme::Current();
            DrawPill(a_pos, a_text, Theme::ToneInk(theme, a_tone), Theme::ToneEdge(theme, a_tone), a_chrome, a_u);
        }

        void DrawHeaderCard(const Card& a_card, const MenuChrome& a_chrome, float a_u)
        {
            const float availW = FUCK::GetContentRegionAvail().x;
            if (availW <= 1.0f) return;

            const auto& theme = Theme::Current();
            const auto* visual = Hud::VisualForRace(a_card.baseRaceId);
            const ImVec4 accent = visual ? VisualColor(visual->peak) : theme.warnInk;

            const float pad = (a_chrome.themed ? 13.0f : 12.0f) * a_u;
            const float embSize = 44.0f * a_u;
            const float embGap = 12.0f * a_u;
            const float rounding = a_chrome.cardRounding * a_u;
            const float rowGap = 5.0f * a_u;

            const std::string title =
                (visual && visual->abilityName && *visual->abilityName)
                    ? std::format("{}  |  {}", a_card.raceName, visual->abilityName)
                    : (a_card.raceName.empty() ? std::string("Unknown Bloodline") : a_card.raceName);

            const std::string masteryText = FormatBadgeText(
                !a_card.drawbacksOn ? "DRAWBACKS OFF" : (a_card.masteryOn ? "MASTERY ON" : "MASTERY OFF"),
                theme.titleCaseLabels);
            const std::string liveText = FormatBadgeText(a_card.livePillText, theme.titleCaseLabels);
            const std::string vampText = FormatBadgeText("VAMPIRE", theme.titleCaseLabels);

            const Theme::StatusTone masteryTone =
                (!a_card.drawbacksOn || a_card.masteryOn) ? Theme::StatusTone::kGood : Theme::StatusTone::kWarn;
            const ImVec2 masteryPill = MeasurePill(masteryText.c_str(), theme.useFlickFont, a_u);
            const ImVec2 livePill = !liveText.empty() ? MeasurePill(liveText.c_str(), theme.useFlickFont, a_u) : ImVec2{};
            const ImVec2 vampPill = a_card.isVampire ? MeasurePill(vampText.c_str(), theme.useFlickFont, a_u) : ImVec2{};

            // Measure every wrapped text block before drawing so the card backdrop fits tightly with no clipping
            const float textLeftOffset = pad + embSize + embGap;
            const float fullRightW = std::max(40.0f * a_u, availW - textLeftOffset - pad);
            // Drop the mastery pill onto the badge row whenever the header panel is too narrow to keep it beside the title
            const bool masteryInline = fullRightW >= masteryPill.x + 120.0f * a_u;
            const float titleWrapW =
                masteryInline ? std::max(40.0f * a_u, fullRightW - masteryPill.x - 10.0f * a_u) : fullRightW;

            ImFont* boldFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular);
            FUCK::PushFontScaled(boldFont, 0.68f);
            const ImVec2 titleSize = FUCK::CalcTextSize(title.c_str(), nullptr, false, titleWrapW);
            FUCK::PopFont();

            const bool hasBadgeRow = !liveText.empty() || a_card.isVampire || !masteryInline;
            const float badgeRowH =
                hasBadgeRow ? std::max({ livePill.y, vampPill.y, masteryInline ? 0.0f : masteryPill.y }) : 0.0f;

            ImVec2 statsSize{};
            if (!a_card.statsSummary.empty()) {
                FUCK::PushFontScaled(
                    FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kLight : FUCK::Font::kRegular), 0.54f);
                statsSize = FUCK::CalcTextSize(a_card.statsSummary.c_str(), nullptr, false, fullRightW);
                FUCK::PopFont();
            }

            const float topRowH = masteryInline ? std::max(titleSize.y, masteryPill.y) : titleSize.y;
            float rightBlockH = topRowH;
            if (hasBadgeRow) rightBlockH += rowGap + badgeRowH;
            if (statsSize.y > 0.0f) rightBlockH += rowGap + statsSize.y;
            const float cardH = pad * 2.0f + std::max(embSize, rightBlockH);

            // PushTextWrapPos takes window-local coordinates while DrawRect and SetCursorScreenPos take screen coordinates
            const float localLeft = FUCK::GetCursorPos().x;
            const ImVec2 cardMin = FUCK::GetCursorScreenPos();
            const ImVec2 cardMax{ cardMin.x + availW, cardMin.y + cardH };

            DrawChromeRect(cardMin, cardMax, a_chrome.cardBg, a_chrome.cardBorder, rounding, 1.0f, a_chrome.themed);

            const ImVec2 embMin{ cardMin.x + pad, cardMin.y + (cardH - embSize) * 0.5f };
            const ImVec2 embMax{ embMin.x + embSize, embMin.y + embSize };
            const ImVec4 embEdge = a_chrome.themed ? a_chrome.rowBorder : ImVec4(accent.x, accent.y, accent.z, 0.55f);
            DrawChromeRect(embMin, embMax, a_chrome.rowBg, embEdge, a_chrome.pillRounding * a_u, 1.2f, a_chrome.themed);

            if (visual) {
                const ImVec2 embCenter{ embMin.x + embSize * 0.5f, embMin.y + embSize * 0.5f };
                if (!EmblemAtlas::Draw(visual->emblemIcon, embCenter, embSize * 0.62f, accent) &&
                    visual->iconGlyph && *visual->iconGlyph) {
                    if (ImFont* iconFont = FlickCompat::Font(FUCK::Font::kGameIcons)) {
                        FUCK::PushFontScaled(iconFont, 0.80f);
                        const ImVec2 gs = FUCK::CalcTextSize(visual->iconGlyph);
                        FUCK::SetCursorScreenPos(
                            ImVec2(embMin.x + (embSize - gs.x) * 0.5f, embMin.y + (embSize - gs.y) * 0.5f));
                        FUCK::TextColored(accent, "%s", visual->iconGlyph);
                        FUCK::PopFont();
                    }
                }
            }

            const float textX = cardMin.x + textLeftOffset;
            float curY = cardMin.y + (cardH - rightBlockH) * 0.5f;

            FUCK::PushFontScaled(boldFont, 0.68f);
            FUCK::PushTextWrapPos(localLeft + textLeftOffset + titleWrapW);
            FUCK::SetCursorScreenPos(ImVec2(textX, curY + (topRowH - titleSize.y) * 0.5f));
            FUCK::TextColored(a_chrome.textPrimary, "%s", title.c_str());
            FUCK::PopTextWrapPos();
            FUCK::PopFont();

            if (masteryInline) {
                DrawTonePill(ImVec2(cardMax.x - pad - masteryPill.x, curY + (topRowH - masteryPill.y) * 0.5f),
                             masteryText.c_str(), masteryTone, a_chrome, a_u);
            }
            curY += topRowH;

            if (hasBadgeRow) {
                curY += rowGap;
                float pillX = textX;
                if (!liveText.empty()) {
                    const ImVec2 pillPos{ pillX, curY + (badgeRowH - livePill.y) * 0.5f };
                    if (a_card.livePillRgb) {
                        const ImVec4 c = VisualColor(*a_card.livePillRgb);
                        DrawPill(pillPos, liveText.c_str(), c, c, a_chrome, a_u);
                    } else {
                        DrawTonePill(pillPos, liveText.c_str(), a_card.livePillTone, a_chrome, a_u);
                    }
                    pillX += livePill.x + 6.0f * a_u;
                }
                if (a_card.isVampire) {
                    DrawTonePill(ImVec2(pillX, curY + (badgeRowH - vampPill.y) * 0.5f), vampText.c_str(),
                                 Theme::StatusTone::kBad, a_chrome, a_u);
                    pillX += vampPill.x + 6.0f * a_u;
                }
                if (!masteryInline) {
                    DrawTonePill(ImVec2(pillX, curY + (badgeRowH - masteryPill.y) * 0.5f), masteryText.c_str(),
                                 masteryTone, a_chrome, a_u);
                }
                curY += badgeRowH;
            }

            if (!a_card.statsSummary.empty()) {
                curY += rowGap;
                FUCK::PushFontScaled(
                    FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kLight : FUCK::Font::kRegular), 0.54f);
                FUCK::PushTextWrapPos(localLeft + textLeftOffset + fullRightW);
                FUCK::SetCursorScreenPos(ImVec2(textX, curY));
                FUCK::TextColored(a_chrome.textMuted, "%s", a_card.statsSummary.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();
            }

            // Advance ImGui's layout cursor past our manual screen-space drawing so the next card starts cleanly below it
            FUCK::SetCursorScreenPos(ImVec2(cardMin.x, cardMax.y));
            FUCK::Dummy(ImVec2(availW, 8.0f * a_u));
        }

        void DrawLiveStatusStrip(const Card& a_card, const MenuChrome& a_chrome, float a_u)
        {
            const float availW = FUCK::GetContentRegionAvail().x;
            if (availW <= 1.0f) return;

            const auto& theme = Theme::Current();
            const auto& snap = a_card.snap;
            std::vector<std::pair<std::string, ImVec4>> rows;

            if (!snap.avgReady) {
                rows.emplace_back("Actor Value Generator missing: stack counters are inert.", theme.badInk);
            }
            for (const auto& missing : a_card.missingPerks) {
                rows.emplace_back(std::format("Missing perk in load order: {}", missing), theme.badInk);
            }
            if (a_card.versatileUnpatched) {
                rows.emplace_back(
                    "Apprentice Versatile Trait detected without an active Provenance Apprentice patch: racial passives and drawbacks remain active.",
                    theme.warnInk);
            }
            if (a_card.versatileActive) {
                rows.emplace_back(
                    "Apprentice Versatile Trait active: racial bloodline passive and drawbacks are traded for +50 Health, Magicka, and Stamina.",
                    theme.suppressedInk);
            } else if (!a_card.activePerks.empty()) {
                std::string joined;
                for (const auto& active : a_card.activePerks) {
                    AppendPart(joined, active);
                }
                rows.emplace_back(std::format("Active Racial Perks: {}", joined), theme.goodInk);
            } else if (a_card.missingPerks.empty()) {
                rows.emplace_back("Active Racial Perks: none active on this character.", a_chrome.textMuted);
            }

            if (!a_card.versatileActive && a_card.baseRaceId == "NordRace") {
                if (!snap.mettleReady) {
                    rows.emplace_back("Sovngarde's Mettle counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* crisisState =
                        snap.crisisActive ? "Active" : (snap.crisisUsedThisFight ? "Spent this fight" : "Ready");
                    rows.emplace_back(
                        std::format("Sovngarde's Mettle: {} / 5  |  Crisis: {}  |  Thu'um Rekindled: {:.1f}s ({})",
                                    snap.mettleStacks, crisisState, snap.voiceRecovery,
                                    snap.thuumCutThisRecovery ? "Cut used" : "Cut ready"),
                        a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "ArgonianRace") {
                if (!snap.histSapReady) {
                    rows.emplace_back("Hist-Sap Surge counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* purgeState = snap.histSapCrisisActive
                                                 ? "Active"
                                                 : (snap.histSapCrisisUsedThisFight ? "Spent this fight" : "Ready");
                    rows.emplace_back(
                        std::format("Hist-Sap Surge: {} / 4  |  Hist Purge: {}", snap.histSapStacks, purgeState),
                        a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "HighElfRace") {
                if (!snap.resonanceReady) {
                    rows.emplace_back("Aetherial Resonance counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* convState = snap.convergenceActive
                                                ? "Active"
                                                : (snap.resonanceStacks >= 5 ? "Ready" : "Building");
                    rows.emplace_back(std::format("Aetherial Resonance: {} / 5  |  Convergence: {}{}",
                                                  snap.resonanceStacks, convState,
                                                  snap.bloodRitualActive ? "  |  Blood Ritual (Health %)" : ""),
                                      a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "OrcRace") {
                if (!snap.oathForgedReady) {
                    rows.emplace_back("Oath-Forged counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* pariahState = snap.pariahActive ? "Active" : "Inactive";
                    rows.emplace_back(
                        std::format("Oath-Forged: {} / 6  |  Unbroken Pariah: {}", snap.orcStacks, pariahState),
                        snap.pariahActive ? theme.suppressedInk : a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "WoodElfRace") {
                if (!snap.greenPactReady) {
                    rows.emplace_back("Green Pact counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* markState = snap.markActive ? "Active" : "Inactive";
                    const char* oathState = (a_card.drawbacksOn && snap.oathBrokenActive) ? "  |  Oath Broken" : "";
                    rows.emplace_back(std::format("Green Pact: {} / 4  |  Mark of the Horn: {}{}", snap.bosmerStacks,
                                                  markState, oathState),
                                      (a_card.drawbacksOn && snap.oathBrokenActive) ? theme.badInk : a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "RedguardRace") {
                const char* stanceState = snap.redguardStance ? "Active" : "Inactive";
                rows.emplace_back(std::format("Shehai: {} / {} steps{}  |  Stance: {}", snap.shehaiCount,
                                              Racials::Shehai().hits.load(), a_card.shehaiActive ? "  |  Active" : "",
                                              stanceState),
                                  a_card.shehaiActive ? theme.suppressedInk : a_chrome.textMuted);
            } else if (!a_card.versatileActive && a_card.baseRaceId == "DarkElfRace") {
                if (!snap.cinderEdgeReady) {
                    rows.emplace_back("Cinder-Edge counter missing from AVG configuration.", theme.badInk);
                } else {
                    const std::string ashState =
                        snap.ashBrandActive ? std::format("Active (T{})", snap.ashBrandTier) : std::string("Inactive");
                    const std::string pyreState =
                        snap.pyreActive
                            ? (snap.pyreStokedStacks > 0 ? std::format("Active (+{} Cinder-Edge)", snap.pyreStokedStacks)
                                                         : std::string("Active"))
                        : snap.pyreUsedThisFight ? std::string("Spent this fight")
                                                 : std::string("Ready");
                    rows.emplace_back(std::format("Cinder-Edge: {} / 3  |  Ash-Brand: {}  |  Veloth's Pyre: {}",
                                                  snap.cinderEdgeStacks, ashState, pyreState),
                                      a_chrome.textMuted);
                    rows.emplace_back(
                        "Veloth's Pyre: once per fight when hostile combat damage drops you to or below threshold, "
                        "consumes 0 to 3 Cinder-Edge stacks to erupt in a 13 to 19 ft volcanic shockwave that shoves "
                        "and staggers foes, inflicts Onryo Dread and 3 to 6s terror, burns for 10 to 17.5 Fire/s over 5s, "
                        "grants +40% Fire Resistance for 20s, and ignites matching Ash-Brand on a right-hand blade "
                        "(any weapon under Any Weapon or Any Source momentum).",
                        a_chrome.textNote);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "ImperialRace") {
                if (!snap.legionReady) {
                    rows.emplace_back("Legion Discipline counter missing from AVG configuration.", theme.badInk);
                } else {
                    const std::string counterState = snap.counterWindowActive ? "Open" : "Closed";
                    const std::string rallyState = snap.riposteRallyActive
                                                       ? std::format("Active ({} rallied)", snap.riposteRalliedCount)
                                                       : std::string("Ready at 5 / 5");
                    rows.emplace_back(std::format("Legion Discipline: {} / 5  |  Counter Window: {}  |  Riposte: {}",
                                                  snap.legionStacks, counterState, rallyState),
                                      a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "KhajiitRace") {
                if (!snap.lunarRhythmReady) {
                    rows.emplace_back("Lunar Rhythm counter missing from AVG configuration.", theme.badInk);
                } else {
                    const char* pounceState = snap.pounceActive ? "Active" : "Inactive";
                    const char* rollState = snap.rollStrikeWindowActive ? "Open" : "Closed";
                    rows.emplace_back(std::format("Lunar Rhythm: {} / 5  |  Jone's Pounce: {}  |  Roll-Strike: {}",
                                                  snap.lunarRhythmStacks, pounceState, rollState),
                                      a_chrome.textMuted);
                }
            } else if (!a_card.versatileActive && a_card.baseRaceId == "BretonRace") {
                if (!snap.riposteReady) {
                    rows.emplace_back("Direnni Riposte counter missing from AVG configuration.", theme.badInk);
                } else {
                    const std::string sealState =
                        snap.riposteStacks >= 3 ? std::string("Ready") : std::string("Building");
                    const std::string timerText =
                        snap.riposteStacks > 0 ? std::format(" ({:.1f}s)", snap.riposteRemaining) : std::string();
                    rows.emplace_back(std::format("Direnni Riposte: {} / 3{}  |  Counter-Seal: {}  |  Silenced: {}",
                                                  snap.riposteStacks, timerText, sealState, snap.silencedCount),
                                      a_chrome.textMuted);
                }
            }

            if (rows.empty()) return;

            const float padX = (a_chrome.themed ? 13.0f : 12.0f) * a_u;
            const float padY = (a_chrome.themed ? 9.0f : 8.0f) * a_u;
            const float rowGap = 3.0f * a_u;
            const float wrapW = std::max(40.0f * a_u, availW - padX * 2.0f);

            ImFont* bodyFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kMedium : FUCK::Font::kRegular);
            FUCK::PushFontScaled(bodyFont, 0.56f);
            float totalH = padY * 2.0f;
            std::vector<float> heights;
            heights.reserve(rows.size());
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const float h = FUCK::CalcTextSize(rows[i].first.c_str(), nullptr, false, wrapW).y;
                heights.push_back(h);
                totalH += h + (i > 0 ? rowGap : 0.0f);
            }
            FUCK::PopFont();

            const float localLeft = FUCK::GetCursorPos().x;
            const ImVec2 min = FUCK::GetCursorScreenPos();
            const ImVec2 max{ min.x + availW, min.y + totalH };
            const float rounding = a_chrome.cardRounding * a_u;
            DrawChromeRect(min, max, a_chrome.rowBg, a_chrome.rowBorder, rounding, 1.0f, a_chrome.themed);

            FUCK::PushFontScaled(bodyFont, 0.56f);
            FUCK::PushTextWrapPos(localLeft + padX + wrapW);
            float y = min.y + padY;
            for (std::size_t i = 0; i < rows.size(); ++i) {
                FUCK::SetCursorScreenPos(ImVec2(min.x + padX, y));
                FUCK::TextColored(rows[i].second, "%s", rows[i].first.c_str());
                y += heights[i] + rowGap;
            }
            FUCK::PopTextWrapPos();
            FUCK::PopFont();

            FUCK::SetCursorScreenPos(ImVec2(min.x, max.y));
            FUCK::Dummy(ImVec2(availW, 10.0f * a_u));
        }

        void DrawDrawbackRow(const CardLine& a_line, const MenuChrome& a_chrome, float a_u)
        {
            const float availW = FUCK::GetContentRegionAvail().x;
            if (availW <= 1.0f) return;

            const auto& theme = Theme::Current();
            const float padX = (a_chrome.themed ? 13.0f : 12.0f) * a_u;
            const float padY = (a_chrome.themed ? 10.0f : 9.0f) * a_u;
            const float gap = 6.0f * a_u;
            const float rounding = a_chrome.cardRounding * a_u;
            const float fullWrapW = std::max(40.0f * a_u, availW - padX * 2.0f);

            const std::string statusText = FormatBadgeText(a_line.status, theme.titleCaseLabels);
            // Stack the status pill above the drawback copy on narrow layouts so long status badges never crush the description
            const ImVec2 pillSize = MeasurePill(statusText.c_str(), theme.useFlickFont, a_u);
            const bool pillInline = fullWrapW >= pillSize.x + 140.0f * a_u;
            const float descWrapW = pillInline ? std::max(40.0f * a_u, fullWrapW - pillSize.x - 10.0f * a_u) : fullWrapW;

            std::string exitLine;
            if (!a_line.halve.empty()) {
                exitLine = std::format("Halved by: {}", a_line.halve);
            }
            if (!a_line.overcome.empty()) {
                if (!exitLine.empty()) exitLine += "  |  ";
                exitLine += std::format("Overcome by: {}", a_line.overcome);
            }

            ImFont* labelFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kLight : FUCK::Font::kRegular);
            ImFont* bodyFont = FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kMedium : FUCK::Font::kRegular);
            FUCK::PushFontScaled(bodyFont, 0.60f);
            const ImVec2 descSize = FUCK::CalcTextSize(a_line.text.c_str(), nullptr, false, descWrapW);
            FUCK::PopFont();

            FUCK::PushFontScaled(labelFont, 0.54f);
            const ImVec2 exitSize =
                !exitLine.empty() ? FUCK::CalcTextSize(exitLine.c_str(), nullptr, false, fullWrapW) : ImVec2{};
            const ImVec2 progLabelSize =
                a_line.showProgress ? FUCK::CalcTextSize(a_line.progressLabel.c_str()) : ImVec2{};
            const ImVec2 noteSize =
                !a_line.note.empty() ? FUCK::CalcTextSize(a_line.note.c_str(), nullptr, false, fullWrapW) : ImVec2{};
            FUCK::PopFont();

            const float topRowH = pillInline ? std::max(descSize.y, pillSize.y) : (pillSize.y + gap + descSize.y);
            const float barTrackH = 6.0f * a_u;
            const bool barInline = a_line.showProgress && (fullWrapW >= progLabelSize.x + 60.0f * a_u);
            const float barRowH =
                !a_line.showProgress ? 0.0f
                : barInline          ? std::max(barTrackH, progLabelSize.y)
                                     : (barTrackH + 4.0f * a_u + progLabelSize.y);

            float cardH = padY * 2.0f + topRowH;
            if (exitSize.y > 0.0f) cardH += gap + exitSize.y;
            if (barRowH > 0.0f) cardH += gap + barRowH;
            if (noteSize.y > 0.0f) cardH += gap + noteSize.y;

            // PushTextWrapPos takes window-local coordinates while DrawRect and SetCursorScreenPos take screen coordinates
            const float localLeft = FUCK::GetCursorPos().x;
            const ImVec2 cardMin = FUCK::GetCursorScreenPos();
            const ImVec2 cardMax{ cardMin.x + availW, cardMin.y + cardH };

            DrawChromeRect(cardMin, cardMax, a_chrome.rowBg, a_chrome.rowBorder, rounding, 1.0f, a_chrome.themed);

            float curY = cardMin.y + padY;
            if (pillInline) {
                FUCK::PushFontScaled(bodyFont, 0.60f);
                FUCK::PushTextWrapPos(localLeft + padX + descWrapW);
                FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY + (topRowH - descSize.y) * 0.5f));
                FUCK::TextColored(a_chrome.textPrimary, "%s", a_line.text.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();

                DrawTonePill(ImVec2(cardMax.x - padX - pillSize.x, curY + (topRowH - pillSize.y) * 0.5f),
                             statusText.c_str(), a_line.tone, a_chrome, a_u);
            } else {
                DrawTonePill(ImVec2(cardMin.x + padX, curY), statusText.c_str(), a_line.tone, a_chrome, a_u);
                FUCK::PushFontScaled(bodyFont, 0.60f);
                FUCK::PushTextWrapPos(localLeft + padX + descWrapW);
                FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY + pillSize.y + gap));
                FUCK::TextColored(a_chrome.textPrimary, "%s", a_line.text.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();
            }
            curY += topRowH;

            if (exitSize.y > 0.0f) {
                curY += gap;
                FUCK::PushFontScaled(labelFont, 0.54f);
                FUCK::PushTextWrapPos(localLeft + padX + fullWrapW);
                FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY));
                FUCK::TextColored(a_chrome.textMuted, "%s", exitLine.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();
                curY += exitSize.y;
            }

            if (a_line.showProgress) {
                curY += gap;
                const float barX = cardMin.x + padX;
                const float barW =
                    barInline ? std::max(20.0f * a_u, fullWrapW - progLabelSize.x - 12.0f * a_u) : fullWrapW;
                const float barY = barInline ? (curY + (barRowH - barTrackH) * 0.5f) : curY;
                const float barRound = a_chrome.themed ? 0.0f : (std::min(1.0f, theme.cardRounding) * a_u);

                FUCK::DrawRectFilled(ImVec2(barX, barY), ImVec2(barX + barW, barY + barTrackH), a_chrome.barTrack,
                                     barRound);
                const float frac = std::clamp(a_line.progress, 0.0f, 1.0f);
                if (frac > 0.0f) {
                    const float fillW = std::max(barTrackH, barW * frac);
                    FUCK::DrawRectFilled(ImVec2(barX, barY), ImVec2(barX + std::min(barW, fillW), barY + barTrackH),
                                         Theme::ToneInk(theme, a_line.tone), barRound);
                }
                if (a_chrome.themed) {
                    FUCK::DrawRect(ImVec2(barX, barY), ImVec2(barX + barW, barY + barTrackH), a_chrome.rowBorder, 0.0f,
                                   1.0f);
                }

                FUCK::PushFontScaled(labelFont, 0.54f);
                if (barInline) {
                    FUCK::SetCursorScreenPos(
                        ImVec2(cardMax.x - padX - progLabelSize.x, curY + (barRowH - progLabelSize.y) * 0.5f));
                } else {
                    FUCK::SetCursorScreenPos(ImVec2(barX, curY + barTrackH + 4.0f * a_u));
                }
                FUCK::TextColored(a_chrome.textMuted, "%s", a_line.progressLabel.c_str());
                FUCK::PopFont();
                curY += barRowH;
            }

            if (noteSize.y > 0.0f) {
                curY += gap;
                FUCK::PushFontScaled(labelFont, 0.52f);
                FUCK::PushTextWrapPos(localLeft + padX + fullWrapW);
                FUCK::SetCursorScreenPos(ImVec2(cardMin.x + padX, curY));
                FUCK::TextColored(a_chrome.textNote, "%s", a_line.note.c_str());
                FUCK::PopTextWrapPos();
                FUCK::PopFont();
            }

            FUCK::SetCursorScreenPos(ImVec2(cardMin.x, cardMax.y));
            FUCK::Dummy(ImVec2(availW, 6.0f * a_u));
        }

        void DrawDrawbackCard(const Card& a_card, const MenuChrome& a_chrome, float a_u)
        {
            const float availW = FUCK::GetContentRegionAvail().x;
            if (availW <= 1.0f) return;

            const auto& theme = Theme::Current();
            // Show which mastery exit set drives the cards so a user missing a perk-overhaul patch sees why vanilla gates appear
            const bool isBosmer = a_card.baseRaceId == "WoodElfRace";
            const bool missingAdamantPatch = a_card.adamantActive && !a_card.adamantPatchActive;
            const bool missingH2HPatch =
                a_card.adamantPatchActive && a_card.handToHandActive && !a_card.handToHandPatchActive && isBosmer;
            const char* heading =
                theme.titleCaseLabels ? "Racial Drawbacks & Earned Mastery" : "RACIAL DRAWBACKS & EARNED MASTERY";
            const char* sourceTag =
                a_card.poePatchActive                                         ? "Paths of Empyrean Patch Active"
                : (a_card.adamantPatchActive && a_card.handToHandPatchActive) ? "Adamant + Hand to Hand Patches Active"
                : missingH2HPatch                                             ? "Adamant Patch Active (Hand to Hand Patch Missing)"
                : (missingAdamantPatch && a_card.handToHandPatchActive)       ? "Hand to Hand Patch Active (Adamant Patch Missing)"
                : missingAdamantPatch                                         ? "Adamant (Patch Not Loaded)"
                : a_card.adamantPatchActive                                   ? "Adamant Patch Active"
                : a_card.poeActive                                            ? "Paths of Empyrean (Patch Not Loaded)"
                                                                              : "Mastery Exits";
            const ImVec4 tagColor =
                (missingAdamantPatch || missingH2HPatch)                              ? theme.warnInk
                : (a_card.poePatchActive || a_card.adamantPatchActive)                ? theme.suppressedInk
                : a_card.poeActive                                                    ? theme.warnInk
                                                                                      : a_chrome.textMuted;

            FUCK::PushFontScaled(FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular),
                                 0.52f);
            const ImVec2 headSize = FUCK::CalcTextSize(heading);
            const ImVec2 tagSize = FUCK::CalcTextSize(sourceTag, nullptr, false, availW);
            const ImVec2 headOrigin = FUCK::GetCursorScreenPos();
            const bool tagInline = headSize.x + tagSize.x + 12.0f * a_u <= availW;
            const float headH = tagInline ? std::max(headSize.y, tagSize.y) : (headSize.y + 3.0f * a_u + tagSize.y);

            FUCK::SetCursorScreenPos(headOrigin);
            FUCK::TextColored(a_chrome.textMuted, "%s", heading);
            if (tagInline) {
                FUCK::SetCursorScreenPos(ImVec2(headOrigin.x + availW - tagSize.x, headOrigin.y));
                FUCK::TextColored(tagColor, "%s", sourceTag);
            } else {
                FUCK::SetCursorScreenPos(ImVec2(headOrigin.x, headOrigin.y + headSize.y + 3.0f * a_u));
                FUCK::TextColoredWrapped(tagColor, "%s", sourceTag);
            }
            FUCK::PopFont();

            FUCK::SetCursorScreenPos(ImVec2(headOrigin.x, headOrigin.y + headH));
            FUCK::Dummy(ImVec2(availW, 6.0f * a_u));

            if (!a_card.knownRace) {
                FUCK::TextDisabledWrapped("%s", "Unknown or custom race: no drawback set applies.");
                return;
            }
            if (a_card.versatileActive) {
                FUCK::TextColoredWrapped(theme.suppressedInk, "%s",
                                         "Versatile Trait active: racial drawbacks are inactive alongside your racial passive.");
                FUCK::Spacing();
            } else if (!a_card.drawbacksOn) {
                FUCK::TextColoredWrapped(theme.goodInk, "%s", "Racial Drawbacks are off.");
                FUCK::Spacing();
            } else if (!a_card.masteryOn) {
                FUCK::TextColoredWrapped(theme.warnInk, "%s",
                                         "Drawback Mastery Progression is off, so skills and perks do not reduce these.");
                FUCK::Spacing();
            }

            for (const auto& line : a_card.lines) {
                DrawDrawbackRow(line, a_chrome, a_u);
            }
        }

        class MyBloodlinePage : public FUCK::ITool
        {
        public:
            const char* Name() const override { return "My Bloodline"; }
            const char* Group() const override { return "Provenance"; }

            void Draw() override
            {
                const auto shared = LatestCard();
                if (!shared) {
                    FUCK::TextDisabledWrapped("%s", "Reading your character...");
                    return;
                }
                const Card& card = *shared;
                if (!card.hasPlayer) {
                    FUCK::TextColoredWrapped(Theme::Current().badInk, "%s", "No player loaded yet.");
                    return;
                }

                const float u = FUCK::UIScale(1.0f);
                const MenuChrome chrome = ResolveChrome(Theme::Current());
                DrawHeaderCard(card, chrome, u);
                DrawLiveStatusStrip(card, chrome, u);
                DrawDrawbackCard(card, chrome, u);
            }
        };

        MyBloodlinePage g_myBloodlinePage;
    }

    void RegisterBloodlinePage()
    {
        FUCK::RegisterTool(&g_myBloodlinePage);
    }
}
