#include "PCH.h"
#include "Racials.h"
#include "RacialSinks.h"
#include "RacialsInternal.h"

#include <string>

namespace
{
    namespace Hub = Racials::Internal;

    [[nodiscard]] std::string ShoutName(RE::HighProcessData* a_high)
    {
        if (!a_high || !a_high->currentShout) return "<none>";
        const auto* name = a_high->currentShout->GetName();
        return (name && *name) ? name : "<unnamed>";
    }

    // What the SHOU record says this word costs, to compare against what the engine is holding
    [[nodiscard]] float RecordRecoveryTime(RE::HighProcessData* a_high)
    {
        if (!a_high || !a_high->currentShout) return 0.0f;
        const auto word = static_cast<std::int32_t>(a_high->currentShoutVariation);
        if (word < 0 || word >= RE::TESShout::VariationIDs::kTotal) return 0.0f;
        return a_high->currentShout->variations[word].recoveryTime;
    }
}

namespace Racials
{
    Snapshot GetSnapshot()
    {
        Snapshot s;
        s.ready = Hub::IsReady();
        s.avgReady = Hub::IsAvgReady();
        s.hitLogRemaining = Sinks::HitLogRemaining();
        s.animTagLogRemaining = Sinks::AnimTagLogRemaining();

        auto* player = Hub::Player();
        Nord::FillSnapshot(player, s);
        Argonian::FillSnapshot(player, s);
        Altmer::FillSnapshot(player, s);
        Dunmer::FillSnapshot(player, s);
        Imperial::FillSnapshot(player, s);
        Khajiit::FillSnapshot(player, s);
        Breton::FillSnapshot(player, s);
        Orsimer::FillSnapshot(player, s);
        Redguard::FillSnapshot(player, s);
        Bosmer::FillSnapshot(player, s);

        if (auto* high = Hub::VoiceBlock(player)) {
            s.voiceBlockFound = true;
            s.voiceState = static_cast<std::int32_t>(high->voiceState.underlying());
            s.shoutWord = static_cast<std::int32_t>(high->currentShoutVariation);
            s.voiceElapsed = high->voiceTimeElapsed;
            s.voiceRecovery = high->voiceRecoveryTime;
            s.shoutWordRecovery = RecordRecoveryTime(high);
            s.shoutName = ShoutName(high);
        }
        return s;
    }

    bool ShehaiActive()
    {
        return Redguard::ShehaiActive();
    }

    bool PrecisionDriving()
    {
        return Orsimer::PrecisionDriving();
    }

    float BloodthirstDamageShare()
    {
        return Orsimer::BloodthirstDamageShare();
    }

    ShehaiTuning& Shehai()
    {
        return Redguard::Shehai();
    }

    void LoadShehaiTuning()
    {
        Redguard::LoadShehaiTuning();
    }

    void ClearBosmerOathPenalty()
    {
        Bosmer::ClearOathPenalty();
    }

    void OnMomentumModeChanged()
    {
        // The Redguard stance decides the TK Dodge discount, and Mode 1 and 2 put every loadout in stance
        Redguard::RefreshOnStateChange(Hub::Player());
        Hub::MarkHudDirty();
    }

    void DebugSetOrcStacks(std::int32_t a_value)
    {
        Orsimer::DebugSetStacks(a_value);
    }

    void DebugSetBosmerStacks(std::int32_t a_value)
    {
        Bosmer::DebugSetStacks(a_value);
    }

    void DebugSetMettleStacks(std::int32_t a_value)
    {
        Nord::DebugSetStacks(a_value);
    }

    void DebugSetHistSapStacks(std::int32_t a_value)
    {
        Argonian::DebugSetStacks(a_value);
    }

    void DebugSetResonanceStacks(std::int32_t a_value)
    {
        Altmer::DebugSetStacks(a_value);
    }

    void DebugSetCinderEdgeStacks(std::int32_t a_value)
    {
        Dunmer::DebugSetStacks(a_value);
    }

    void DebugSetLegionStacks(std::int32_t a_value)
    {
        Imperial::DebugSetStacks(a_value);
    }

    void DebugSetLunarRhythmStacks(std::int32_t a_value)
    {
        Khajiit::DebugSetStacks(a_value);
    }

    void DebugSetRiposteStacks(std::int32_t a_value)
    {
        Breton::DebugSetStacks(a_value);
    }

    std::int32_t MettleStacks()
    {
        return Nord::Stacks(Hub::Player());
    }

    void StartHitLog(std::int32_t a_hits)
    {
        Sinks::StartHitLog(a_hits);
    }

    void StartAnimTagLog(std::int32_t a_tags)
    {
        Sinks::StartAnimTagLog(a_tags);
    }

    void RequestHudRefresh()
    {
        Hub::MarkHudDirty();
    }
}
