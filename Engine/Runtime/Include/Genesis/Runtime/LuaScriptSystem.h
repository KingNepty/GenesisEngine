#pragma once

/// @file LuaScriptSystem.h
/// @brief Lua-driven gameplay script system with ECS component integration.

#include <Genesis/Gameplay/GameplaySystem.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

#include <unordered_map>
#include <unordered_set>
#include <string>

struct lua_State;

namespace Genesis::Gameplay
{
class GameplayWorld;
struct GameplayEvent;
}

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Runtime
{

class LuaScriptSystem final : public Gameplay::GameplaySystem
{
public:
    LuaScriptSystem() = default;
    ~LuaScriptSystem() override;

    LuaScriptSystem(const LuaScriptSystem&) = delete;
    LuaScriptSystem& operator=(const LuaScriptSystem&) = delete;

    void SetSandboxEnabled(bool enabled) { m_sandboxEnabled = enabled; }

    void OnBeginPlay(Gameplay::GameplayWorld& world) override;
    void OnEndPlay(Gameplay::GameplayWorld& world) override;
    void OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt) override;
    void OnUpdate(Gameplay::GameplayWorld& world, f32 dt) override;

    static bool DiscoverScriptVariables(const std::string& scriptPath,
                                        Gameplay::ScriptComponent::ScriptInstance& script);

private:
    static constexpr i32 kLuaNoRef = -2;

    void InitializeLua(Gameplay::GameplayWorld& world);
    void ShutdownLua(Gameplay::GameplayWorld& world);

    void RegisterBindings();
    void ApplySandbox();

    void TickScripts(Gameplay::GameplayWorld& world, f32 dt);
    void FlushPendingControllerIntents(ECS::Registry& registry);
    void DispatchEvents(Gameplay::GameplayWorld& world, const Gameplay::GameplayEvent* events, usize count);

    bool EnsureScriptLoaded(ECS::Registry& registry,
                            ECS::Entity entity,
                            Gameplay::ScriptComponent::ScriptInstance& script);
    bool LoadScriptChunk(Gameplay::ScriptComponent::ScriptInstance& script, const std::string& resolvedPath);
    void ReleaseScriptRefs(Gameplay::ScriptComponent::ScriptInstance& script);

    bool CallFunctionRef(i32 functionRef,
                         ECS::Entity entity,
                         f32 dt,
                         Gameplay::ScriptComponent::ScriptInstance* scriptContext);
    bool CallEventFunctionRef(i32 functionRef,
                              ECS::Entity entity,
                              const Gameplay::GameplayEvent& event,
                              Gameplay::ScriptComponent::ScriptInstance* scriptContext);

    [[nodiscard]] u64 ReadScriptWriteToken(const std::string& path) const;
    void CleanupMissingEntities(ECS::Registry& registry);

    void RememberEventName(u64 hash, const char* name);
    [[nodiscard]] std::string LookupEventName(u64 hash) const;

    static u64 PackEntity(ECS::Entity entity);
    static ECS::Entity UnpackEntity(u64 encoded);

    static LuaScriptSystem* GetSelf(lua_State* L);

    // Lua C API bindings
    static int Lua_Vec3(lua_State* L);
    static int Lua_Vec3Add(lua_State* L);
    static int Lua_Vec3Sub(lua_State* L);
    static int Lua_Vec3Mul(lua_State* L);

    static int Lua_TransformSetPosition(lua_State* L);
    static int Lua_TransformGetPosition(lua_State* L);
    static int Lua_TransformTranslate(lua_State* L);
    static int Lua_TransformSetScale(lua_State* L);
    static int Lua_TransformGetScale(lua_State* L);

    static int Lua_HealthModify(lua_State* L);
    static int Lua_HealthGet(lua_State* L);
    static int Lua_HealthSet(lua_State* L);

    static int Lua_CharacterControllerSetScriptDriven(lua_State* L);
    static int Lua_CharacterControllerSetMoveInput(lua_State* L);
    static int Lua_CharacterControllerSetMoveSpeed(lua_State* L);
    static int Lua_CharacterControllerSetJumpImpulse(lua_State* L);
    static int Lua_CharacterControllerJump(lua_State* L);

    static int Lua_AnimatorSetFloat(lua_State* L);
    static int Lua_AnimatorSetInt(lua_State* L);
    static int Lua_AnimatorSetBool(lua_State* L);
    static int Lua_AnimatorSetTrigger(lua_State* L);
    static int Lua_AnimatorGetFloat(lua_State* L);
    static int Lua_AnimatorGetInt(lua_State* L);
    static int Lua_AnimatorGetBool(lua_State* L);
    static int Lua_AnimatorApplyControllerFromPublic(lua_State* L);

    static int Lua_ECSHasComponent(lua_State* L);
    static int Lua_ECSGetComponent(lua_State* L);
    static int Lua_ECSSetComponent(lua_State* L);

    static int Lua_InputIsPressed(lua_State* L);
    static int Lua_InputIsHeld(lua_State* L);
    static int Lua_InputGetValue(lua_State* L);
    static int Lua_InputIsKeyDown(lua_State* L);
    static int Lua_InputIsMouseDown(lua_State* L);
    static int Lua_InputIsGamepadPressed(lua_State* L);

    static int Lua_EventBusPublish(lua_State* L);

    static int Lua_WorldRaycast(lua_State* L);
    static int Lua_WorldOverlapSphere(lua_State* L);

    static int Lua_ScriptGetNumber(lua_State* L);
    static int Lua_ScriptSetNumber(lua_State* L);
    static int Lua_ScriptGetPublicNumber(lua_State* L);
    static int Lua_ScriptSetPublicNumber(lua_State* L);
    static int Lua_ScriptGetPrivateNumber(lua_State* L);
    static int Lua_ScriptSetPrivateNumber(lua_State* L);

    static int Lua_Hash(lua_State* L);

    bool ReadEntityArg(lua_State* L, int argIndex, ECS::Entity& outEntity) const;

    void PushVec3(lua_State* L, f32 x, f32 y, f32 z) const;
    bool ReadVec3(lua_State* L, int index, f32& x, f32& y, f32& z) const;

private:
    struct PendingControllerIntent
    {
        bool hasScriptDriven = false;
        bool scriptDriven = false;
        bool hasMoveInput = false;
        f32 moveForward = 0.0f;
        f32 moveRight = 0.0f;
        bool hasMoveSpeed = false;
        f32 moveSpeed = 0.0f;
        bool hasJumpImpulse = false;
        f32 jumpImpulse = 0.0f;
        bool jumpRequested = false;
    };

    lua_State* m_lua = nullptr;
    Gameplay::GameplayWorld* m_world = nullptr;
    f32 m_currentDt = 0.0f;
    bool m_sandboxEnabled = true;
    bool m_gamepadLogIssued = false;

    std::unordered_set<u64> m_seenEntities{};
    std::unordered_map<u64, std::string> m_eventNameByHash{};
    std::unordered_map<u64, PendingControllerIntent> m_pendingControllerIntents{};
    Gameplay::ScriptComponent::ScriptInstance* m_activeScript = nullptr;
    ECS::Entity m_activeScriptEntity = ECS::Entity::Invalid();
};

} // namespace Genesis::Runtime
