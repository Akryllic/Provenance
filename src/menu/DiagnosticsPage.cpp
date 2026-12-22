#include "PCH.h"
#include "MenuInternal.h"

#include "Racials.h"

namespace MenuDetail
{
    namespace
    {
        int g_orcOverride{ 0 };
        int g_bosmerOverride{ 0 };
        int g_mettleOverride{ 0 };
        int g_histSapOverride{ 0 };
        int g_resonanceOverride{ 0 };
        int g_cinderEdgeOverride{ 0 };
        int g_legionOverride{ 0 };
        int g_lunarOverride{ 0 };
        int g_riposteOverride{ 0 };
        int g_hitLogCount{ 20 };
        int g_animTagLogCount{ 20 };

        class DiagnosticsPage : public FUCK::ITool
        {
        public:
            const char* Name() const override { return "Diagnostics"; }
            const char* Group() const override { return "Provenance"; }

            // Draw runs on FLICK's render thread so all reads use LatestCard and all game mutations dispatch via RunOnGame.
            void Draw() override
            {
                const auto card = LatestCard();
                if (!card) {
                    FUCK::TextDisabledWrapped("%s", "Reading game state...");
                    return;
                }
                const auto& snap = card->snap;

                const auto& theme = Theme::Current();
                if (FUCK::CollapsingHeader("Crosshair (Green Pact Inspector)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    FUCK::TextUnformatted(card->crosshair.c_str());
                }

                if (FUCK::CollapsingHeader("Shouts (Recovery Inspector)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (!snap.voiceBlockFound) {
                        FUCK::TextColoredWrapped(theme.badInk, "%s", "No high process on the player yet.");
                    } else {
                        FUCK::Text("Recovery   %.2f s (record %.2f s)", snap.voiceRecovery, snap.shoutWordRecovery);
                        FUCK::Text("Shout      %s (word %d)", snap.shoutName.c_str(), snap.shoutWord);
                        FUCK::Text("State      %d", snap.voiceState);
                        FUCK::Text("Elapsed    %.2f s", snap.voiceElapsed);
                        FUCK::TextDisabledWrapped("%s", "Shout and word clear before recovery reaches zero.");
                    }
                }

                if (FUCK::CollapsingHeader("Stack Override Testers", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (!snap.avgReady) {
                        FUCK::TextColoredWrapped(theme.badInk, "%s", "Actor Value Generator missing; counters are inert.");
                    } else {
                        FUCK::Text("Oath-Forged      %d of 6", snap.orcStacks);
                        FUCK::Text("Green Pact Oath  %d of 4", snap.bosmerStacks);

                        FUCK::SliderInt("Oath-Forged Override", &g_orcOverride, 0, 6);
                        if (FUCK::Button("Apply Oath-Forged")) {
                            RunOnGame([value = g_orcOverride]() { Racials::DebugSetOrcStacks(value); });
                        }

                        FUCK::SliderInt("Green Pact Oath Override", &g_bosmerOverride, 0, 4);
                        if (FUCK::Button("Apply Green Pact Oath")) {
                            RunOnGame([value = g_bosmerOverride]() { Racials::DebugSetBosmerStacks(value); });
                        }

                        FUCK::Text("Sovngarde's Mettle  %d of 5", snap.mettleStacks);
                        FUCK::SliderInt("Sovngarde's Mettle Override", &g_mettleOverride, 0, 5);
                        if (FUCK::Button("Apply Sovngarde's Mettle")) {
                            RunOnGame([value = g_mettleOverride]() { Racials::DebugSetMettleStacks(value); });
                        }

                        FUCK::Text("Hist-Sap Surge      %d of 4", snap.histSapStacks);
                        FUCK::SliderInt("Hist-Sap Surge Override", &g_histSapOverride, 0, 4);
                        if (FUCK::Button("Apply Hist-Sap Surge")) {
                            RunOnGame([value = g_histSapOverride]() { Racials::DebugSetHistSapStacks(value); });
                        }

                        FUCK::Text("Aetherial Resonance %d of 5", snap.resonanceStacks);
                        FUCK::SliderInt("Aetherial Resonance Override", &g_resonanceOverride, 0, 5);
                        if (FUCK::Button("Apply Aetherial Resonance")) {
                            RunOnGame([value = g_resonanceOverride]() { Racials::DebugSetResonanceStacks(value); });
                        }

                        FUCK::Text("Cinder-Edge         %d of 3", snap.cinderEdgeStacks);
                        FUCK::SliderInt("Cinder-Edge Override", &g_cinderEdgeOverride, 0, 3);
                        if (FUCK::Button("Apply Cinder-Edge")) {
                            RunOnGame([value = g_cinderEdgeOverride]() { Racials::DebugSetCinderEdgeStacks(value); });
                        }

                        FUCK::Text("Legion Discipline   %d of 5", snap.legionStacks);
                        FUCK::SliderInt("Legion Discipline Override", &g_legionOverride, 0, 5);
                        if (FUCK::Button("Apply Legion Discipline")) {
                            RunOnGame([value = g_legionOverride]() { Racials::DebugSetLegionStacks(value); });
                        }

                        FUCK::Text("Lunar Rhythm        %d of 5", snap.lunarRhythmStacks);
                        FUCK::SliderInt("Lunar Rhythm Override", &g_lunarOverride, 0, 5);
                        if (FUCK::Button("Apply Lunar Rhythm")) {
                            RunOnGame([value = g_lunarOverride]() { Racials::DebugSetLunarRhythmStacks(value); });
                        }

                        FUCK::Text("Direnni Riposte     %d of 3", snap.riposteStacks);
                        FUCK::SliderInt("Direnni Riposte Override", &g_riposteOverride, 0, 3);
                        if (FUCK::Button("Apply Direnni Riposte")) {
                            RunOnGame([value = g_riposteOverride]() { Racials::DebugSetRiposteStacks(value); });
                        }
                    }
                }

                if (FUCK::CollapsingHeader("Logging", ImGuiTreeNodeFlags_DefaultOpen)) {
                    // spdlog level changes are thread-safe so they apply immediately without waiting for the game thread.
                    const auto level = spdlog::get_level();
                    const auto levelButton = [&](const char* a_label, spdlog::level::level_enum a_level) {
                        if (level == a_level) {
                            FUCK::TextColored(theme.goodInk, "[%s]", a_label);
                        } else if (FUCK::Button(a_label)) {
                            spdlog::set_level(a_level);
                            spdlog::flush_on(a_level);
                            logger::info("Log level set to {}.", a_label);
                        }
                    };

                    FUCK::Text("%s", "Log Level:");
                    FUCK::SameLine();
                    levelButton("Info", spdlog::level::info);
                    FUCK::SameLine();
                    levelButton("Debug", spdlog::level::debug);
                    FUCK::SameLine();
                    levelButton("Trace", spdlog::level::trace);
                    FUCK::TextDisabledWrapped("%s", "Debug logs every stack change, hit classification, and combat exit.");

                    FUCK::SeparatorText("Hit Log");
                    FUCK::SliderInt("Hits to Log", &g_hitLogCount, 1, 100);
                    if (FUCK::Button(snap.hitLogRemaining > 0 ? "Stop Hit Log" : "Start Hit Log")) {
                        RunOnGame([value = snap.hitLogRemaining > 0 ? 0 : g_hitLogCount]() {
                            Racials::StartHitLog(value);
                        });
                    }
                    if (snap.hitLogRemaining > 0) {
                        FUCK::SameLine();
                        FUCK::TextColored(theme.goodInk, "%d remaining", snap.hitLogRemaining);
                    }

                    FUCK::SeparatorText("Dodge Tag Log");
                    FUCK::SliderInt("Tags to Log", &g_animTagLogCount, 1, 100);
                    if (FUCK::Button(snap.animTagLogRemaining > 0 ? "Stop Dodge Tag Log" : "Start Dodge Tag Log")) {
                        RunOnGame([value = snap.animTagLogRemaining > 0 ? 0 : g_animTagLogCount]() {
                            Racials::StartAnimTagLog(value);
                        });
                    }
                    if (snap.animTagLogRemaining > 0) {
                        FUCK::SameLine();
                        FUCK::TextColored(theme.goodInk, "%d remaining", snap.animTagLogRemaining);
                    }
                }
            }
        };

        DiagnosticsPage g_diagnosticsPage;
    }

    void RegisterDiagnosticsPage()
    {
        FUCK::RegisterTool(&g_diagnosticsPage);
    }
}
