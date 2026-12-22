#include "PCH.h"
#include "GreenPact.h"
#include "GreenPactInternal.h"

#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

#include "CallSite.h"
#include "Menu.h"
#include "Notify.h"

namespace
{
    namespace GP = GreenPact::Internal;

    // Returning false skips DispelAlteredStates, Story Manager events, and perk entry points on a refused press
    constexpr bool BLOCK_RETURNS_FALSE = false;

    // TESActivateEvent and vfunc 0x37 both fire inside one ActivateRef call, so collapse them onto one decision
    constexpr float SAME_ACTIVATE_WINDOW = 0.05f;

    constexpr std::string_view PROMPT_BLOCK_SAFE = "Forbidden by the Green Pact";
    constexpr std::string_view PROMPT_BLOCK_PENALTY = "Forbidden: Breaks the Green Pact (90m)";
    constexpr std::string_view SUFFIX_BREAK_HARVEST = " (Breaks Green Pact, 90m)";
    constexpr std::string_view SUFFIX_BREAK_FOOD = " (Breaks Green Pact if Eaten, 90m)";

    struct RecentCheck
    {
        const RE::TESObjectREFR* target{ nullptr };
        const RE::TESObjectREFR* activator{ nullptr };
        std::chrono::steady_clock::time_point when{};
        bool refused{ false };
    };

    enum class CrosshairVerdict : std::uint8_t
    {
        kAllowed = 0,
        kForbiddenBlockSafe,
        kForbiddenBlockPenalty,
        kForbiddenPenaltyHarvest,
        kForbiddenFood,
    };

    struct CrosshairCacheKey
    {
        RE::FormID baseFormID{ 0 };
        GreenPact::Mode mode{ GreenPact::Mode::kOff };
        bool drawbacksOn{ false };
        bool castPenalty{ false };
        bool useChoppableList{ false };
        bool playerOathState{ false };
        std::uint64_t formListSig{ 0 };

        bool operator==(const CrosshairCacheKey&) const = default;
    };

    struct CrosshairCache
    {
        CrosshairCacheKey key{};
        CrosshairVerdict verdict{ CrosshairVerdict::kAllowed };
        bool valid{ false };
    };

    std::mutex g_refuseMutex;
    std::chrono::steady_clock::time_point g_lastNotify{};
    RecentCheck g_recentCheck{};

    // Accessed only on the game thread by SendHUDMessage, OnGameLoaded, LoadSettings, and LoadForms
    CrosshairCache g_crosshairCache{};

    [[nodiscard]] std::string ObjectDisplayName(const RE::TESObjectREFR* a_ref, const RE::TESBoundObject* a_base)
    {
        if (a_ref) {
            if (const char* name = a_ref->GetName(); name && *name) {
                return name;
            }
        }
        if (a_base) {
            if (const char* name = a_base->GetName(); name && *name) {
                return name;
            }
        }
        return {};
    }

    void CastPenalty(RE::Actor* a_actor)
    {
        auto* spell = GP::PenaltySpell();
        if (!spell || !a_actor) {
            return;
        }
        if (auto* caster = a_actor->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
            caster->CastSpellImmediate(spell, false, a_actor, 1.0f, false, 0.0f, a_actor);
        }
    }

    [[nodiscard]] bool ClaimNotifySlot(std::chrono::steady_clock::time_point a_now)
    {
        const auto elapsed = std::chrono::duration<float>(a_now - g_lastNotify).count();
        if (g_lastNotify.time_since_epoch().count() != 0 && elapsed < GP::NotifyCooldown()) {
            return false;
        }
        g_lastNotify = a_now;
        return true;
    }

    void AnnounceRefusal(RE::Actor* a_actor, bool a_castSpell)
    {
        bool shouldNotify = false;
        {
            std::scoped_lock lock(g_refuseMutex);
            shouldNotify = ClaimNotifySlot(std::chrono::steady_clock::now());
        }
        if (!shouldNotify) {
            return;
        }

        // Notify::Show also passes the engine's cancel-if-already-queued flag, on top of the cooldown
        Notify::Show(GP::MessageText().c_str());

        if (a_castSpell) {
            CastPenalty(a_actor);
        }
    }

    void ReplaceFirstPromptLine(RE::HUDData* a_data, std::string_view a_prompt)
    {
        std::string text = a_data->text.c_str() ? a_data->text.c_str() : "";
        const auto firstBreak = text.find('\n');
        if (firstBreak != std::string::npos) {
            text = std::string(a_prompt) + text.substr(firstBreak);
        } else {
            text = std::string(a_prompt);
        }
        a_data->text = text.c_str();
        a_data->type = RE::HUD_MESSAGE_TYPE::kSetCrosshairTargetTextOnly;
    }

    // Append onto the action line instead of adding a third line so HUD weight/value sub-bars below line two never overlap.
    void AppendPromptWarning(RE::HUDData* a_data, std::string_view a_suffix)
    {
        std::string text = a_data->text.c_str() ? a_data->text.c_str() : "";
        if (text.find(a_suffix) != std::string::npos) {
            return;
        }
        const auto firstBreak = text.find('\n');
        if (firstBreak != std::string::npos) {
            text.insert(firstBreak, a_suffix);
        } else {
            text += a_suffix;
        }
        a_data->text = text.c_str();
    }

    [[nodiscard]] bool Refuse(const RE::TESObjectREFR* a_targetRef, const RE::TESBoundObject* a_base,
                              const RE::TESBoundObject* a_produce, RE::TESObjectREFR* a_activatorRef)
    {
        if (!GP::IsReady() || !a_base) {
            return false;
        }

        const auto mode = GreenPact::CurrentMode();
        // The other drawbacks check this switch through a record condition, this one has to ask in code
        if (!Menu::RacialNegativesEnabled() || mode == GreenPact::Mode::kOff) {
            return false;
        }

        // Rule out most activations early, this runs on every one
        auto* actor = GP::GetOathBoundActor(a_activatorRef);
        if (!actor) {
            return false;
        }

        if (!GP::IsForbidden(a_base, a_produce)) {
            return false;
        }

        const bool refused = mode == GreenPact::Mode::kBlock;
        bool shouldNotify = false;
        {
            std::scoped_lock lock(g_refuseMutex);
            const auto now = std::chrono::steady_clock::now();
            if (a_targetRef && a_targetRef == g_recentCheck.target && a_activatorRef == g_recentCheck.activator &&
                g_recentCheck.when.time_since_epoch().count() != 0 &&
                std::chrono::duration<float>(now - g_recentCheck.when).count() < SAME_ACTIVATE_WINDOW) {
                return g_recentCheck.refused;
            }
            g_recentCheck = { a_targetRef, a_activatorRef, now, refused };
            shouldNotify = ClaimNotifySlot(now);
        }

        const std::string targetName = ObjectDisplayName(a_targetRef, a_base);
        const bool isPlayer = actor->IsPlayerRef();

        if (!refused) {
            logger::debug("Green Pact: penalised {:08X} (produce {:08X}) for {:08X}", a_base->GetFormID(),
                          a_produce ? a_produce->GetFormID() : 0, actor->GetFormID());
            // The harvest goes through here, so the penalty cannot wait out the message cooldown or a quick second pick would be free
            CastPenalty(actor);
            if (isPlayer) {
                GreenPact::RecordViolation(actor, a_base->GetFormID(), targetName, false);
            } else if (shouldNotify) {
                Notify::Show(GP::MessageText().c_str());
            }
            return false;
        }

        logger::debug("Green Pact: refused {:08X} (produce {:08X}) for {:08X}", a_base->GetFormID(),
                      a_produce ? a_produce->GetFormID() : 0, actor->GetFormID());

        if (GP::CastPenaltySpell()) {
            if (shouldNotify) {
                CastPenalty(actor);
                if (isPlayer) {
                    GreenPact::RecordViolation(actor, a_base->GetFormID(), targetName, false);
                } else {
                    Notify::Show(GP::MessageText().c_str());
                }
            }
            return true;
        }

        if (isPlayer) {
            GreenPact::RecordBlockedHarvest(a_base->GetFormID(), targetName);
        }
        if (shouldNotify) {
            if (!targetName.empty()) {
                const std::string msg = std::format("Forbidden by the Green Pact: {}.", targetName);
                Notify::Show(msg.c_str());
            } else {
                Notify::Show(GP::MessageText().c_str());
            }
        }
        return true;
    }

    // Activate is vfunc 0x37 on TESFlora, TESObjectTREE, TESObjectACTI and TESFurniture, each with its own vtable
    // Overrides TESBoundObject::Activate slot 0x37 on each form vtable (CommonLibSSE-NG/include/RE/T/TESBoundObject.h:44, CommonLibSSE-NG/include/RE/T/TESFlora.h:32, CommonLibSSE-NG/include/RE/T/TESObjectTREE.h:83, CommonLibSSE-NG/include/RE/T/TESObjectACTI.h:70, CommonLibSSE-NG/include/RE/T/TESFurniture.h:125)
    template <class TForm, bool HasProduce>
    struct ActivateHook
    {
        static bool thunk(TForm* a_self, RE::TESObjectREFR* a_targetRef, RE::TESObjectREFR* a_activatorRef,
                          std::uint8_t a_arg3, RE::TESBoundObject* a_object, std::int32_t a_targetCount)
        {
            // produceItem is a plain member on both TESFlora and TESObjectTREE, so a_self reaches it without a cast
            const RE::TESBoundObject* produce = nullptr;
            if constexpr (HasProduce) {
                produce = a_self ? a_self->produceItem : nullptr;
            }

            if (Refuse(a_targetRef, a_self, produce, a_activatorRef)) {
                return BLOCK_RETURNS_FALSE;
            }

            return func(a_self, a_targetRef, a_activatorRef, a_arg3, a_object, a_targetCount);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    [[nodiscard]] bool RefuseActivateEvent(RE::TESObjectREFR* a_targetRef, RE::TESObjectREFR* a_activatorRef)
    {
        if (!a_targetRef) {
            return false;
        }
        auto* base = a_targetRef->GetBaseObject();
        if (!base) {
            return false;
        }
        return Refuse(a_targetRef, base, GP::GetProduce(base), a_activatorRef);
    }

    // TESObjectREFR::ActivateRef dispatches TESActivateEvent before vfunc 0x37, which queues OnActivate on scripted plants such as Nirnroot
    struct SendActivateSE
    {
        static void thunk(RE::ScriptEventSourceHolder* a_holder,
                          const RE::NiPointer<RE::TESObjectREFR>& a_objectActivated,
                          const RE::NiPointer<RE::TESObjectREFR>& a_actionRef)
        {
            if (RefuseActivateEvent(a_objectActivated.get(), a_actionRef.get())) {
                return;
            }
            func(a_holder, a_objectActivated, a_actionRef);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // AE inlines SendActivateEvent into ActivateRef and calls BSTEventSource<TESActivateEvent>::SendEvent directly
    struct SendActivateAE
    {
        static void thunk(RE::BSTEventSource<RE::TESActivateEvent>* a_source, const RE::TESActivateEvent* a_event)
        {
            if (a_event && RefuseActivateEvent(a_event->objectActivated.get(), a_event->actionRef.get())) {
                return;
            }
            func(a_source, a_event);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    template <class TForm, bool HasProduce>
    void InstallOne(std::string_view a_name)
    {
        // VTABLE[0] is the object's main vtable, the others are for its base classes
        // All four come with SE and AE ids, so no hand written offsets are needed
        REL::Relocation<std::uintptr_t> vtbl{ TForm::VTABLE[0] };
        ActivateHook<TForm, HasProduce>::func = vtbl.write_vfunc(0x37, ActivateHook<TForm, HasProduce>::thunk);
        logger::info("Green Pact: hooked {}::Activate (vfunc 0x37).", a_name);
    }

    template <class T>
    void WriteThunkCall(std::uintptr_t a_src)
    {
        auto& trampoline = SKSE::GetTrampoline();
        T::func = trampoline.write_call<5>(a_src, T::thunk);
    }

    // The activation prompt is a HUDData message whose text is the prompt, name and tag on separate lines
    // Hooks UIMessageQueue::AddMessage to rewrite HUDData::text for crosshairRef (CommonLibSSE-NG/include/RE/H/HUDData.h:14,33-34, CommonLibSSE-NG/include/RE/U/UIMessageQueue.h:24)
    struct SendHUDMessage
    {
        static void thunk(RE::UIMessageQueue* a_this, const RE::BSFixedString& a_menuName, RE::UI_MESSAGE_TYPE a_type,
                          RE::IUIMessageData* a_data)
        {
            // Check mode and Bosmer oath before resolving crosshairRef so other races skip the handle refcount
            if (a_data && GP::IsReady()) {
                const auto mode = GreenPact::CurrentMode();
                const bool drawbacksOn = Menu::RacialNegativesEnabled();
                const bool playerOathState = mode != GreenPact::Mode::kOff && drawbacksOn &&
                                             GP::GetOathBoundActor(RE::PlayerCharacter::GetSingleton()) != nullptr;
                if (playerOathState) {
                    auto* data = static_cast<RE::HUDData*>(a_data);
                    const bool hasPrompt = data->show && data->text.c_str() && *data->text.c_str();
                    if (hasPrompt) {
                        if (const auto crossHairRef = data->crosshairRef.get()) {
                            if (const auto* base = crossHairRef->GetBaseObject()) {
                                // Keep per-ref harvested checks outside the base-form cache so one picked ref never masks unpicked refs of the same base
                                const bool harvested =
                                    base->Is(RE::FormType::Flora, RE::FormType::Tree) &&
                                    (crossHairRef->formFlags & RE::TESObjectREFR::RecordFlags::kHarvested) != 0;
                                if (!harvested) {
                                    const RE::FormID baseId = base->GetFormID();
                                    const bool castPenalty = GP::CastPenaltySpell();
                                    const CrosshairCacheKey key{ baseId,
                                                                 mode,
                                                                 drawbacksOn,
                                                                 castPenalty,
                                                                 GP::UseChoppableTreeList(),
                                                                 playerOathState,
                                                                 GP::FormListSignature() };

                                    CrosshairVerdict verdict = CrosshairVerdict::kAllowed;
                                    if (baseId != 0 && g_crosshairCache.valid && g_crosshairCache.key == key) {
                                        verdict = g_crosshairCache.verdict;
                                    } else {
                                        const auto* produce = GP::GetProduce(base);
                                        if (GP::IsForbidden(base, produce)) {
                                            if (mode == GreenPact::Mode::kBlock) {
                                                verdict = castPenalty ? CrosshairVerdict::kForbiddenBlockPenalty
                                                                      : CrosshairVerdict::kForbiddenBlockSafe;
                                            } else {
                                                verdict = CrosshairVerdict::kForbiddenPenaltyHarvest;
                                            }
                                        } else if (const auto* alchemy = base->As<RE::AlchemyItem>();
                                                   GreenPact::IsForbiddenFood(alchemy)) {
                                            verdict = CrosshairVerdict::kForbiddenFood;
                                        }
                                        if (baseId != 0) {
                                            g_crosshairCache = { key, verdict, true };
                                        }
                                    }

                                    // Plain newline-delimited text only, never emit raw HTML tags into Scaleform TextField
                                    switch (verdict) {
                                    case CrosshairVerdict::kForbiddenBlockSafe:
                                        ReplaceFirstPromptLine(data, PROMPT_BLOCK_SAFE);
                                        break;
                                    case CrosshairVerdict::kForbiddenBlockPenalty:
                                        ReplaceFirstPromptLine(data, PROMPT_BLOCK_PENALTY);
                                        break;
                                    case CrosshairVerdict::kForbiddenPenaltyHarvest:
                                        AppendPromptWarning(data, SUFFIX_BREAK_HARVEST);
                                        break;
                                    case CrosshairVerdict::kForbiddenFood:
                                        AppendPromptWarning(data, SUFFIX_BREAK_FOOD);
                                        break;
                                    case CrosshairVerdict::kAllowed:
                                    default:
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            func(a_this, a_menuName, a_type, a_data);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace GreenPact::Internal
{
    void ClearCrosshairCache() noexcept
    {
        g_crosshairCache = {};
    }
}

namespace GreenPact
{
    void NotifyOathBroken()
    {
        // Shares AnnounceRefusal's cooldown so eating and harvesting cannot talk over each other
        AnnounceRefusal(nullptr, false);
    }

    void OnGameLoaded()
    {
        Internal::ClearCrosshairCache();
        std::scoped_lock lock(g_refuseMutex);
        g_recentCheck = {};
    }

    void Install()
    {
        if (!Internal::IsReady()) {
            logger::info("Green Pact: not ready, hooks not installed.");
            return;
        }

        InstallOne<RE::TESFlora, true>("TESFlora");
        InstallOne<RE::TESObjectTREE, true>("TESObjectTREE");
        InstallOne<RE::TESObjectACTI, false>("TESObjectACTI");
        InstallOne<RE::TESFurniture, false>("TESFurniture");

        const bool ae = REL::Module::IsAE();
        REL::Relocation<std::uintptr_t> activateTarget{ RELOCATION_ID(19369, 19796), REL::Relocate(0x37B, 0x434) };
        const auto activateSite = activateTarget.address();
        const auto activateDest = CallSite::Destination(activateSite);
        const auto holderSingleton = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(14108, 14298) }.address();
        const auto sendActivate = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(19666, 20038) }.address();
        // Verified across all three runtimes, patchsite 19796+0x434/5, 1.7.104:19796+0x434/5, 1.5.97:19369+0x37B/5
        const bool activateAnchored = CallSite::Destination(activateSite - (ae ? 0x42 : 0x10)) == holderSingleton;
        if (CallSite::Hookable(activateDest, sendActivate, activateAnchored)) {
            const bool chained = !CallSite::InExe(activateDest);
            if (ae) {
                WriteThunkCall<SendActivateAE>(activateSite);
            } else {
                WriteThunkCall<SendActivateSE>(activateSite);
            }
            logger::info("Green Pact: hooked TESActivateEvent dispatch{}.",
                         chained ? ", behind another plugin's hook" : "");
        } else {
            logger::error("Green Pact: TESActivateEvent hook skipped, SkyrimSE.exe+{:X} is not a verified activate "
                          "event call.",
                          activateSite - REL::Module::get().base());
        }

        REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(39535, 40621), REL::Relocate(0x289, 0x280) };
        const auto site = target.address();
        const auto dest = CallSite::Destination(site);
        const auto queueGlobal = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(514285, 400445) }.address();
        const auto addMessage = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(13530, 13631) }.address();
        // Another plugin may have hooked this call already (community-shaders/skyrim-community-shaders/src/Utils/VersionedRelocation.h:55-60), so the UIMessageQueue::GetSingleton load right before it proves it's the right spot (CommonLibSSE-NG/src/RE/U/UIMessageQueue.cpp:10,17)
        // Verified across all three runtimes, patchsite 40621+0x280/5, 1.7.104:40621+0x280/5, 1.5.97:39535+0x289/5
        const bool anchored = CallSite::RcxLoadEndingAt(site) == queueGlobal;
        if (CallSite::Hookable(dest, addMessage, anchored)) {
            const bool chained = !CallSite::InExe(dest);
            WriteThunkCall<SendHUDMessage>(site);
            logger::info("Green Pact: hooked the crosshair prompt{}.",
                         chained ? ", behind another plugin's hook" : "");
        } else {
            logger::error("Green Pact: crosshair prompt skipped, SkyrimSE.exe+{:X} is not a verified HUD "
                          "message call.",
                          site - REL::Module::get().base());
        }

        logger::info("Green Pact enforcement active.");
    }
}
