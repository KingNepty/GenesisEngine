#include <Genesis/Runtime/LuaScriptSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/GameplayEventQueue.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Physics/PhysicsQueries.h>

extern "C"
{
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <filesystem>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <string_view>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Game;
static constexpr const char* kVec3MetaName = "Genesis.Vec3";

[[nodiscard]] static int ResolveArgIndex(lua_State* L, int index)
{
    return (lua_istable(L, 1) != 0) ? (index + 1) : index;
}

[[nodiscard]] static std::string LuaValueToString(lua_State* L, int index)
{
    if (lua_isstring(L, index) == 0)
    {
        return {};
    }

    size_t length = 0;
    const char* value = lua_tolstring(L, index, &length);
    if (value == nullptr || length == 0)
    {
        return {};
    }

    return std::string(value, length);
}

[[nodiscard]] static bool StringEqualsIgnoreCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
    {
        return false;
    }

    for (usize i = 0; i < a.size(); ++i)
    {
        const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
        const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] static Platform::Key KeyFromName(std::string_view name)
{
    using Key = Platform::Key;

    struct KeyPair
    {
        std::string_view name;
        Key key;
    };

    static constexpr std::array<KeyPair, 24> kKeys = {
        KeyPair{"W", Key::W},
        KeyPair{"A", Key::A},
        KeyPair{"S", Key::S},
        KeyPair{"D", Key::D},
        KeyPair{"Q", Key::Q},
        KeyPair{"E", Key::E},
        KeyPair{"SPACE", Key::Space},
        KeyPair{"LEFTSHIFT", Key::LeftShift},
        KeyPair{"RIGHTSHIFT", Key::RightShift},
        KeyPair{"LEFTCTRL", Key::LeftControl},
        KeyPair{"RIGHTCTRL", Key::RightControl},
        KeyPair{"ENTER", Key::Enter},
        KeyPair{"ESCAPE", Key::Escape},
        KeyPair{"TAB", Key::Tab},
        KeyPair{"UP", Key::Up},
        KeyPair{"DOWN", Key::Down},
        KeyPair{"LEFT", Key::Left},
        KeyPair{"RIGHT", Key::Right},
        KeyPair{"F1", Key::F1},
        KeyPair{"F2", Key::F2},
        KeyPair{"F3", Key::F3},
        KeyPair{"F4", Key::F4},
        KeyPair{"F5", Key::F5},
        KeyPair{"F12", Key::F12},
    };

    for (const KeyPair& pair : kKeys)
    {
        if (StringEqualsIgnoreCase(name, pair.name))
        {
            return pair.key;
        }
    }

    return Key::Unknown;
}

[[nodiscard]] static Platform::MouseButton MouseButtonFromName(std::string_view name)
{
    using Button = Platform::MouseButton;
    if (StringEqualsIgnoreCase(name, "LEFT"))
    {
        return Button::Left;
    }
    if (StringEqualsIgnoreCase(name, "RIGHT"))
    {
        return Button::Right;
    }
    if (StringEqualsIgnoreCase(name, "MIDDLE"))
    {
        return Button::Middle;
    }

    return Button::Left;
}

static void PushFunctionWithSelf(lua_State* L, LuaScriptSystem* self, const char* name, lua_CFunction fn)
{
    lua_pushlightuserdata(L, self);
    lua_pushcclosure(L, fn, 1);
    lua_setfield(L, -2, name);
}

static void MergeNumericTableDefaults(lua_State* L,
                                      int tableIndex,
                                      const char* fieldName,
                                      std::unordered_map<std::string, f64>& ioState)
{
    const int absTableIndex = lua_absindex(L, tableIndex);
    lua_getfield(L, absTableIndex, fieldName);
    if (lua_istable(L, -1) == 0)
    {
        lua_pop(L, 1);
        return;
    }

    lua_pushnil(L);
    while (lua_next(L, -2) != 0)
    {
        if (lua_isstring(L, -2) != 0 && lua_isnumber(L, -1) != 0)
        {
            size_t keyLength = 0;
            const char* key = lua_tolstring(L, -2, &keyLength);
            if (key != nullptr && keyLength > 0)
            {
                const std::string keyString(key, keyLength);
                if (ioState.find(keyString) == ioState.end())
                {
                    ioState.emplace(keyString, static_cast<f64>(lua_tonumber(L, -1)));
                }
            }
        }

        lua_pop(L, 1);
    }

    lua_pop(L, 1);
}

static void MergeAnimatorAssetTableDefaults(
    lua_State* L,
    int tableIndex,
    const char* fieldName,
    std::unordered_map<std::string, std::string>& ioState)
{
    const int absTableIndex = lua_absindex(L, tableIndex);
    lua_getfield(L, absTableIndex, fieldName);
    if (lua_istable(L, -1) == 0)
    {
        lua_pop(L, 1);
        return;
    }

    lua_pushnil(L);
    while (lua_next(L, -2) != 0)
    {
        if (lua_isstring(L, -2) != 0)
        {
            size_t keyLength = 0;
            const char* key = lua_tolstring(L, -2, &keyLength);
            if (key != nullptr && keyLength > 0)
            {
                const std::string keyString(key, keyLength);
                const std::string pathValue = LuaValueToString(L, -1);
                auto [it, inserted] = ioState.emplace(keyString, pathValue);
                if (!inserted && it->second.empty() && !pathValue.empty())
                {
                    it->second = pathValue;
                }
            }
        }

        lua_pop(L, 1);
    }

    lua_pop(L, 1);
}

static void MergeScriptDefaultsFromTable(lua_State* L,
                                         int tableIndex,
                                         Gameplay::ScriptComponent::ScriptInstance& script)
{
    MergeNumericTableDefaults(L, tableIndex, "Public", script.numericState);
    MergeNumericTableDefaults(L, tableIndex, "Private", script.privateNumericState);
    MergeAnimatorAssetTableDefaults(L, tableIndex, "PublicAnimators", script.publicAnimatorAssets);
}

[[nodiscard]] static Gameplay::ScriptComponent::ScriptInstance* ResolveScriptInstance(
    ECS::Registry* registry,
    ECS::Entity entity,
    Gameplay::ScriptComponent::ScriptInstance* activeScript,
    ECS::Entity activeEntity)
{
    if (registry == nullptr)
    {
        return nullptr;
    }

    Gameplay::ScriptComponent* scriptComponent = registry->TryGetComponent<Gameplay::ScriptComponent>(entity);
    if (scriptComponent == nullptr)
    {
        return nullptr;
    }

    if (activeScript != nullptr && activeEntity == entity)
    {
        return activeScript;
    }

    if (scriptComponent->scripts.empty())
    {
        return nullptr;
    }

    return &scriptComponent->scripts[0];
}

[[nodiscard]] static Scene::AnimatorParameter* FindAnimatorParameter(
    Scene::AnimatorComponent& animator,
    const std::string& name)
{
    for (Scene::AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == name)
        {
            return &parameter;
        }
    }

    return nullptr;
}

[[nodiscard]] static const Scene::AnimatorParameter* FindAnimatorParameter(
    const Scene::AnimatorComponent& animator,
    const std::string& name)
{
    for (const Scene::AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == name)
        {
            return &parameter;
        }
    }

    return nullptr;
}

[[nodiscard]] static f32 AnimatorParameterToFloat(const Scene::AnimatorParameter& parameter)
{
    switch (parameter.type)
    {
        case Scene::AnimatorParameterType::Float:
            return parameter.floatValue;
        case Scene::AnimatorParameterType::Int:
            return static_cast<f32>(parameter.intValue);
        case Scene::AnimatorParameterType::Bool:
            return parameter.boolValue ? 1.0f : 0.0f;
        case Scene::AnimatorParameterType::Trigger:
            return parameter.triggerArmed ? 1.0f : 0.0f;
    }

    return 0.0f;
}

[[nodiscard]] static i32 AnimatorParameterToInt(const Scene::AnimatorParameter& parameter)
{
    switch (parameter.type)
    {
        case Scene::AnimatorParameterType::Float:
            return static_cast<i32>(parameter.floatValue);
        case Scene::AnimatorParameterType::Int:
            return parameter.intValue;
        case Scene::AnimatorParameterType::Bool:
            return parameter.boolValue ? 1 : 0;
        case Scene::AnimatorParameterType::Trigger:
            return parameter.triggerArmed ? 1 : 0;
    }

    return 0;
}

[[nodiscard]] static bool AnimatorParameterToBool(const Scene::AnimatorParameter& parameter)
{
    switch (parameter.type)
    {
        case Scene::AnimatorParameterType::Float:
            return parameter.floatValue != 0.0f;
        case Scene::AnimatorParameterType::Int:
            return parameter.intValue != 0;
        case Scene::AnimatorParameterType::Bool:
            return parameter.boolValue;
        case Scene::AnimatorParameterType::Trigger:
            return parameter.triggerArmed;
    }

    return false;
}

[[nodiscard]] std::string ResolveScriptPathForRead(const std::string& path)
{
    if (path.empty())
    {
        return {};
    }

    std::error_code ec;
    std::filesystem::path rawPath(path);

    if (rawPath.is_absolute())
    {
        return rawPath.lexically_normal().string();
    }

    if (std::filesystem::exists(rawPath, ec) && !ec)
    {
        return rawPath.lexically_normal().string();
    }

    std::filesystem::path probeDir = std::filesystem::current_path(ec);
    if (ec)
    {
        return path;
    }

    while (true)
    {
        const std::filesystem::path candidate = probeDir / rawPath;
        ec.clear();
        if (std::filesystem::exists(candidate, ec) && !ec)
        {
            return candidate.lexically_normal().string();
        }

        const std::filesystem::path parent = probeDir.parent_path();
        if (parent.empty() || parent == probeDir)
        {
            break;
        }

        probeDir = parent;
    }

    return path;
}

} // namespace

LuaScriptSystem::~LuaScriptSystem()
{
    if (m_lua != nullptr)
    {
        lua_close(m_lua);
        m_lua = nullptr;
    }
}

void LuaScriptSystem::OnBeginPlay(Gameplay::GameplayWorld& world)
{
    m_world = &world;
    InitializeLua(world);
}

void LuaScriptSystem::OnEndPlay(Gameplay::GameplayWorld& world)
{
    ShutdownLua(world);
    m_world = nullptr;
    m_seenEntities.clear();
    m_eventNameByHash.clear();
    m_pendingControllerIntents.clear();
    m_activeScript = nullptr;
    m_activeScriptEntity = ECS::Entity::Invalid();
    m_gamepadLogIssued = false;
}

void LuaScriptSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    (void)fixedDt;

    const Span<const Gameplay::GameplayEvent> fixedEvents = world.Events().FixedEvents();
    DispatchEvents(world, fixedEvents.Data(), fixedEvents.Size());
}

void LuaScriptSystem::OnUpdate(Gameplay::GameplayWorld& world, f32 dt)
{
    if (ECS::Registry* registry = world.GetRegistry(); registry != nullptr)
    {
        ECS::Query<ECS::Write<Gameplay::CharacterControllerComponent>> query(*registry);
        query.ForEach([](Gameplay::CharacterControllerComponent& controller)
        {
            controller.scriptMoveInputSubmitted = false;
        });
    }

    TickScripts(world, dt);

    const Span<const Gameplay::GameplayEvent> frameEvents = world.Events().FrameEvents();
    DispatchEvents(world, frameEvents.Data(), frameEvents.Size());

    const Span<const Gameplay::GameplayEvent> deferredEvents = world.Events().DeferredEvents();
    DispatchEvents(world, deferredEvents.Data(), deferredEvents.Size());
}

bool LuaScriptSystem::DiscoverScriptVariables(const std::string& scriptPath,
                                              Gameplay::ScriptComponent::ScriptInstance& script)
{
    const std::string resolvedPath = ResolveScriptPathForRead(scriptPath);
    const char* loadPath = scriptPath.c_str();
    if (!resolvedPath.empty())
    {
        loadPath = resolvedPath.c_str();
    }

    if (loadPath == nullptr || loadPath[0] == '\0')
    {
        return false;
    }

    lua_State* discoverState = luaL_newstate();
    if (discoverState == nullptr)
    {
        return false;
    }

    luaL_requiref(discoverState, "_G", luaopen_base, 1);
    lua_pop(discoverState, 1);
    luaL_requiref(discoverState, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(discoverState, 1);
    luaL_requiref(discoverState, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(discoverState, 1);
    luaL_requiref(discoverState, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(discoverState, 1);

    lua_pushcfunction(discoverState, &LuaScriptSystem::Lua_Hash);
    lua_setglobal(discoverState, "Hash");

    const int loadResult = luaL_loadfile(discoverState, loadPath);
    if (loadResult != LUA_OK)
    {
        lua_close(discoverState);
        return false;
    }

    const int runResult = lua_pcall(discoverState, 0, 1, 0);
    if (runResult != LUA_OK)
    {
        lua_close(discoverState);
        return false;
    }

    const bool returnedModuleTable = (lua_istable(discoverState, -1) != 0);
    if (returnedModuleTable)
    {
        MergeScriptDefaultsFromTable(discoverState, -1, script);
    }
    else
    {
        lua_pushglobaltable(discoverState);
        MergeScriptDefaultsFromTable(discoverState, -1, script);
        lua_pop(discoverState, 1);
    }

    lua_pop(discoverState, 1);
    lua_close(discoverState);
    return true;
}

void LuaScriptSystem::InitializeLua(Gameplay::GameplayWorld& world)
{
    (void)world;

    if (m_lua != nullptr)
    {
        lua_close(m_lua);
        m_lua = nullptr;
    }

    m_lua = luaL_newstate();
    if (m_lua == nullptr)
    {
        GEN_LOG_ERROR(kLogCategory, "[LuaScriptSystem] Failed to create Lua VM");
        return;
    }

    luaL_requiref(m_lua, "_G", luaopen_base, 1);
    lua_pop(m_lua, 1);

    luaL_requiref(m_lua, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(m_lua, 1);

    luaL_requiref(m_lua, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(m_lua, 1);

    luaL_requiref(m_lua, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(m_lua, 1);

    luaL_requiref(m_lua, LUA_OSLIBNAME, luaopen_os, 1);
    lua_pop(m_lua, 1);

    if (m_sandboxEnabled)
    {
        ApplySandbox();
    }

    RegisterBindings();
}

void LuaScriptSystem::ShutdownLua(Gameplay::GameplayWorld& world)
{
    if (m_lua == nullptr)
    {
        return;
    }

    ECS::Registry* registry = world.GetRegistry();
    if (registry != nullptr)
    {
        ECS::Query<ECS::Write<Gameplay::ScriptComponent>> query(*registry);
        query.ForEachWithEntity([&](ECS::Entity, Gameplay::ScriptComponent& scriptComponent)
        {
            for (Gameplay::ScriptComponent::ScriptInstance& script : scriptComponent.scripts)
            {
                ReleaseScriptRefs(script);
                script.loaded = false;
                script.createdCalled = false;
                script.lastWriteTimeToken = 0;
                script.privateNumericState.clear();
            }
        });
    }

    lua_close(m_lua);
    m_lua = nullptr;
}

void LuaScriptSystem::RegisterBindings()
{
    if (m_lua == nullptr)
    {
        return;
    }

    luaL_newmetatable(m_lua, kVec3MetaName);
    PushFunctionWithSelf(m_lua, this, "__add", &LuaScriptSystem::Lua_Vec3Add);
    PushFunctionWithSelf(m_lua, this, "__sub", &LuaScriptSystem::Lua_Vec3Sub);
    PushFunctionWithSelf(m_lua, this, "__mul", &LuaScriptSystem::Lua_Vec3Mul);
    lua_pushvalue(m_lua, -1);
    lua_setfield(m_lua, -2, "__index");
    lua_pop(m_lua, 1);

    lua_pushlightuserdata(m_lua, this);
    lua_pushcclosure(m_lua, &LuaScriptSystem::Lua_Vec3, 1);
    lua_setglobal(m_lua, "vec3");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "SetPosition", &LuaScriptSystem::Lua_TransformSetPosition);
    PushFunctionWithSelf(m_lua, this, "GetPosition", &LuaScriptSystem::Lua_TransformGetPosition);
    PushFunctionWithSelf(m_lua, this, "Translate", &LuaScriptSystem::Lua_TransformTranslate);
    PushFunctionWithSelf(m_lua, this, "SetScale", &LuaScriptSystem::Lua_TransformSetScale);
    PushFunctionWithSelf(m_lua, this, "GetScale", &LuaScriptSystem::Lua_TransformGetScale);
    lua_setglobal(m_lua, "Transform");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "Modify", &LuaScriptSystem::Lua_HealthModify);
    PushFunctionWithSelf(m_lua, this, "Get", &LuaScriptSystem::Lua_HealthGet);
    PushFunctionWithSelf(m_lua, this, "Set", &LuaScriptSystem::Lua_HealthSet);
    lua_setglobal(m_lua, "Health");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "SetScriptDriven", &LuaScriptSystem::Lua_CharacterControllerSetScriptDriven);
    PushFunctionWithSelf(m_lua, this, "SetMoveInput", &LuaScriptSystem::Lua_CharacterControllerSetMoveInput);
    PushFunctionWithSelf(m_lua, this, "SetMoveSpeed", &LuaScriptSystem::Lua_CharacterControllerSetMoveSpeed);
    PushFunctionWithSelf(m_lua, this, "SetJumpImpulse", &LuaScriptSystem::Lua_CharacterControllerSetJumpImpulse);
    PushFunctionWithSelf(m_lua, this, "Jump", &LuaScriptSystem::Lua_CharacterControllerJump);
    lua_setglobal(m_lua, "CharacterController");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "SetFloat", &LuaScriptSystem::Lua_AnimatorSetFloat);
    PushFunctionWithSelf(m_lua, this, "SetInt", &LuaScriptSystem::Lua_AnimatorSetInt);
    PushFunctionWithSelf(m_lua, this, "SetBool", &LuaScriptSystem::Lua_AnimatorSetBool);
    PushFunctionWithSelf(m_lua, this, "SetTrigger", &LuaScriptSystem::Lua_AnimatorSetTrigger);
    PushFunctionWithSelf(m_lua, this, "GetFloat", &LuaScriptSystem::Lua_AnimatorGetFloat);
    PushFunctionWithSelf(m_lua, this, "GetInt", &LuaScriptSystem::Lua_AnimatorGetInt);
    PushFunctionWithSelf(m_lua, this, "GetBool", &LuaScriptSystem::Lua_AnimatorGetBool);
    PushFunctionWithSelf(
        m_lua,
        this,
        "ApplyControllerFromPublic",
        &LuaScriptSystem::Lua_AnimatorApplyControllerFromPublic);
    lua_setglobal(m_lua, "Animator");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "HasComponent", &LuaScriptSystem::Lua_ECSHasComponent);
    PushFunctionWithSelf(m_lua, this, "GetComponent", &LuaScriptSystem::Lua_ECSGetComponent);
    PushFunctionWithSelf(m_lua, this, "SetComponent", &LuaScriptSystem::Lua_ECSSetComponent);
    lua_setglobal(m_lua, "ECS");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "IsPressed", &LuaScriptSystem::Lua_InputIsPressed);
    PushFunctionWithSelf(m_lua, this, "IsHeld", &LuaScriptSystem::Lua_InputIsHeld);
    PushFunctionWithSelf(m_lua, this, "Value", &LuaScriptSystem::Lua_InputGetValue);
    PushFunctionWithSelf(m_lua, this, "IsKeyDown", &LuaScriptSystem::Lua_InputIsKeyDown);
    PushFunctionWithSelf(m_lua, this, "IsMouseDown", &LuaScriptSystem::Lua_InputIsMouseDown);
    PushFunctionWithSelf(m_lua, this, "IsGamepadPressed", &LuaScriptSystem::Lua_InputIsGamepadPressed);
    lua_setglobal(m_lua, "Input");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "Publish", &LuaScriptSystem::Lua_EventBusPublish);
    lua_setglobal(m_lua, "EventBus");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "Raycast", &LuaScriptSystem::Lua_WorldRaycast);
    PushFunctionWithSelf(m_lua, this, "OverlapSphere", &LuaScriptSystem::Lua_WorldOverlapSphere);
    lua_setglobal(m_lua, "World");

    lua_newtable(m_lua);
    PushFunctionWithSelf(m_lua, this, "GetNumber", &LuaScriptSystem::Lua_ScriptGetNumber);
    PushFunctionWithSelf(m_lua, this, "SetNumber", &LuaScriptSystem::Lua_ScriptSetNumber);
    PushFunctionWithSelf(m_lua, this, "GetPublicNumber", &LuaScriptSystem::Lua_ScriptGetPublicNumber);
    PushFunctionWithSelf(m_lua, this, "SetPublicNumber", &LuaScriptSystem::Lua_ScriptSetPublicNumber);
    PushFunctionWithSelf(m_lua, this, "GetPrivateNumber", &LuaScriptSystem::Lua_ScriptGetPrivateNumber);
    PushFunctionWithSelf(m_lua, this, "SetPrivateNumber", &LuaScriptSystem::Lua_ScriptSetPrivateNumber);
    lua_setglobal(m_lua, "Script");

    lua_pushlightuserdata(m_lua, this);
    lua_pushcclosure(m_lua, &LuaScriptSystem::Lua_Hash, 1);
    lua_setglobal(m_lua, "Hash");
}

void LuaScriptSystem::ApplySandbox()
{
    if (m_lua == nullptr)
    {
        return;
    }

    lua_getglobal(m_lua, "os");
    if (lua_istable(m_lua, -1) != 0)
    {
        lua_pushnil(m_lua);
        lua_setfield(m_lua, -2, "execute");

        lua_pushnil(m_lua);
        lua_setfield(m_lua, -2, "remove");

        lua_pushnil(m_lua);
        lua_setfield(m_lua, -2, "rename");

        lua_pushnil(m_lua);
        lua_setfield(m_lua, -2, "setlocale");

        lua_pushnil(m_lua);
        lua_setfield(m_lua, -2, "tmpname");
    }
    lua_pop(m_lua, 1);
}

void LuaScriptSystem::TickScripts(Gameplay::GameplayWorld& world, f32 dt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr || m_lua == nullptr)
    {
        return;
    }

    m_world = &world;
    m_currentDt = dt;

    ECS::Query<ECS::Write<Gameplay::ScriptComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity, Gameplay::ScriptComponent& scriptComponent)
    {
        if (scriptComponent.scripts.empty())
        {
            return;
        }

        const u64 entityKey = PackEntity(entity);
        m_seenEntities.insert(entityKey);

        for (Gameplay::ScriptComponent::ScriptInstance& script : scriptComponent.scripts)
        {
            if (script.scriptPath.empty())
            {
                continue;
            }

            if (!EnsureScriptLoaded(*registry, entity, script))
            {
                continue;
            }

            if (!script.createdCalled)
            {
                if (script.onCreateRef != kLuaNoRef)
                {
                    const bool ok = CallFunctionRef(script.onCreateRef, entity, 0.0f, &script);
                    if (!ok)
                    {
                        continue;
                    }
                }
                script.createdCalled = true;
            }

            if (script.onUpdateRef != kLuaNoRef)
            {
                static_cast<void>(CallFunctionRef(script.onUpdateRef, entity, dt, &script));
            }
        }
    });

    FlushPendingControllerIntents(*registry);

    CleanupMissingEntities(*registry);
}

void LuaScriptSystem::FlushPendingControllerIntents(ECS::Registry& registry)
{
    if (m_pendingControllerIntents.empty())
    {
        return;
    }

    for (auto& [entityKey, pending] : m_pendingControllerIntents)
    {
        const ECS::Entity entity = UnpackEntity(entityKey);
        if (!registry.IsAlive(entity))
        {
            continue;
        }

        Gameplay::CharacterControllerComponent* controller =
            registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
        if (controller == nullptr &&
            (pending.hasScriptDriven || pending.hasMoveInput || pending.hasMoveSpeed || pending.hasJumpImpulse ||
             pending.jumpRequested))
        {
            controller = &registry.AddComponent<Gameplay::CharacterControllerComponent>(entity);
        }

        if (controller == nullptr)
        {
            continue;
        }

        if (pending.hasScriptDriven)
        {
            controller->scriptDriven = pending.scriptDriven;
            if (!controller->scriptDriven)
            {
                controller->scriptMoveForward = 0.0f;
                controller->scriptMoveRight = 0.0f;
                controller->scriptMoveInputSubmitted = false;
                controller->scriptJumpRequested = false;
            }
        }

        if (pending.hasMoveInput)
        {
            controller->scriptMoveForward = pending.moveForward;
            controller->scriptMoveRight = pending.moveRight;
            controller->scriptMoveInputSubmitted = true;
        }

        if (pending.hasMoveSpeed)
        {
            controller->moveSpeed = std::max(0.0f, pending.moveSpeed);
        }

        if (pending.hasJumpImpulse)
        {
            controller->jumpVelocity = std::max(0.0f, pending.jumpImpulse);
        }

        if (pending.jumpRequested)
        {
            controller->scriptJumpRequested = true;
        }
    }

    m_pendingControllerIntents.clear();
}

void LuaScriptSystem::DispatchEvents(Gameplay::GameplayWorld& world, const Gameplay::GameplayEvent* events, usize count)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr || m_lua == nullptr || events == nullptr || count == 0)
    {
        return;
    }

    m_world = &world;

    for (usize i = 0; i < count; ++i)
    {
        const Gameplay::GameplayEvent& evt = events[i];
        if (!evt.target.IsValid() || !registry->IsAlive(evt.target))
        {
            continue;
        }

        Gameplay::ScriptComponent* scriptComponent = registry->TryGetComponent<Gameplay::ScriptComponent>(evt.target);
        if (scriptComponent == nullptr || scriptComponent->scripts.empty())
        {
            continue;
        }

        m_seenEntities.insert(PackEntity(evt.target));

        for (Gameplay::ScriptComponent::ScriptInstance& script : scriptComponent->scripts)
        {
            if (script.scriptPath.empty())
            {
                continue;
            }

            if (!EnsureScriptLoaded(*registry, evt.target, script))
            {
                continue;
            }

            if (script.onEventRef != kLuaNoRef)
            {
                static_cast<void>(CallEventFunctionRef(script.onEventRef, evt.target, evt, &script));
            }
        }
    }
}

bool LuaScriptSystem::EnsureScriptLoaded(ECS::Registry& registry,
                                         ECS::Entity entity,
                                         Gameplay::ScriptComponent::ScriptInstance& script)
{
    if (m_lua == nullptr)
    {
        return false;
    }

    const std::string resolvedPath = ResolveScriptPathForRead(script.scriptPath);
    const u64 writeToken = ReadScriptWriteToken(resolvedPath);
    const bool changed = (writeToken != 0 && writeToken != script.lastWriteTimeToken);

    if (!script.loaded || changed)
    {
        if (!LoadScriptChunk(script, resolvedPath))
        {
            script.loaded = false;
            return false;
        }

        script.lastWriteTimeToken = writeToken;

        if (script.stateRef == kLuaNoRef)
        {
            lua_newtable(m_lua);
            script.stateRef = luaL_ref(m_lua, LUA_REGISTRYINDEX);
        }

        if (changed)
        {
            GEN_LOG_INFO(kLogCategory,
                         "[LuaScriptSystem] Hot reloaded script '%s' for entity %u:%u",
                         script.scriptPath.c_str(),
                         entity.index,
                         entity.generation);
        }
    }

    if (!registry.IsAlive(entity))
    {
        return false;
    }

    return script.loaded;
}

bool LuaScriptSystem::LoadScriptChunk(Gameplay::ScriptComponent::ScriptInstance& script,
                                      const std::string& resolvedPath)
{
    if (m_lua == nullptr)
    {
        return false;
    }

    ReleaseScriptRefs(script);

    const char* loadPath = script.scriptPath.c_str();
    if (!resolvedPath.empty())
    {
        loadPath = resolvedPath.c_str();
    }

    const int loadResult = luaL_loadfile(m_lua, loadPath);
    if (loadResult != LUA_OK)
    {
        const char* err = lua_tostring(m_lua, -1);
        GEN_LOG_ERROR(kLogCategory,
                      "[LuaScriptSystem] Failed to load script '%s' (resolved '%s'): %s",
                      script.scriptPath.c_str(),
                      loadPath,
                      (err != nullptr) ? err : "unknown Lua load error");
        lua_pop(m_lua, 1);
        return false;
    }

    script.chunkRef = luaL_ref(m_lua, LUA_REGISTRYINDEX);

    lua_rawgeti(m_lua, LUA_REGISTRYINDEX, script.chunkRef);
    const int runResult = lua_pcall(m_lua, 0, 1, 0);
    if (runResult != LUA_OK)
    {
        const char* err = lua_tostring(m_lua, -1);
        GEN_LOG_ERROR(kLogCategory,
                      "[LuaScriptSystem] Failed to execute script '%s': %s",
                      script.scriptPath.c_str(),
                      (err != nullptr) ? err : "unknown Lua runtime error");
        lua_pop(m_lua, 1);
        return false;
    }

    const bool returnedModuleTable = (lua_istable(m_lua, -1) != 0);

    auto loadFunction = [&](const char* name) -> i32
    {
        if (returnedModuleTable)
        {
            lua_getfield(m_lua, -1, name);
        }
        else
        {
            lua_getglobal(m_lua, name);
        }

        if (lua_isfunction(m_lua, -1) == 0)
        {
            lua_pop(m_lua, 1);
            return kLuaNoRef;
        }

        return luaL_ref(m_lua, LUA_REGISTRYINDEX);
    };

    script.onCreateRef = loadFunction("OnCreate");
    script.onUpdateRef = loadFunction("OnUpdate");
    script.onEventRef = loadFunction("OnEvent");

    if (returnedModuleTable)
    {
        MergeScriptDefaultsFromTable(m_lua, -1, script);
    }
    else
    {
        lua_pushglobaltable(m_lua);
        MergeScriptDefaultsFromTable(m_lua, -1, script);
        lua_pop(m_lua, 1);
    }

    lua_pop(m_lua, 1);

    script.loaded = true;
    script.createdCalled = false;
    script.editorVariablesDiscovered = true;
    return true;
}

void LuaScriptSystem::ReleaseScriptRefs(Gameplay::ScriptComponent::ScriptInstance& script)
{
    if (m_lua == nullptr)
    {
        script.chunkRef = kLuaNoRef;
        script.onCreateRef = kLuaNoRef;
        script.onUpdateRef = kLuaNoRef;
        script.onEventRef = kLuaNoRef;
        script.stateRef = kLuaNoRef;
        return;
    }

    auto unref = [&](i32& ref)
    {
        if (ref != kLuaNoRef)
        {
            luaL_unref(m_lua, LUA_REGISTRYINDEX, ref);
            ref = kLuaNoRef;
        }
    };

    unref(script.chunkRef);
    unref(script.onCreateRef);
    unref(script.onUpdateRef);
    unref(script.onEventRef);

    // State is intentionally preserved across hot reloads. It is released on EndPlay.
}

bool LuaScriptSystem::CallFunctionRef(i32 functionRef,
                                      ECS::Entity entity,
                                      f32 dt,
                                      Gameplay::ScriptComponent::ScriptInstance* scriptContext)
{
    if (m_lua == nullptr || functionRef == kLuaNoRef)
    {
        return false;
    }

    lua_rawgeti(m_lua, LUA_REGISTRYINDEX, functionRef);
    if (lua_isfunction(m_lua, -1) == 0)
    {
        lua_pop(m_lua, 1);
        return false;
    }

    const ECS::Entity previousActiveEntity = m_activeScriptEntity;
    Gameplay::ScriptComponent::ScriptInstance* previousActiveScript = m_activeScript;
    m_activeScriptEntity = entity;
    m_activeScript = scriptContext;

    lua_pushinteger(m_lua, static_cast<lua_Integer>(PackEntity(entity)));
    if (dt > 0.0f)
    {
        lua_pushnumber(m_lua, static_cast<lua_Number>(dt));
        if (lua_pcall(m_lua, 2, 0, 0) != LUA_OK)
        {
            const char* err = lua_tostring(m_lua, -1);
            GEN_LOG_ERROR(kLogCategory,
                          "[LuaScriptSystem] Script callback failed: %s",
                          (err != nullptr) ? err : "unknown Lua callback error");
            lua_pop(m_lua, 1);
            m_activeScriptEntity = previousActiveEntity;
            m_activeScript = previousActiveScript;
            return false;
        }
        m_activeScriptEntity = previousActiveEntity;
        m_activeScript = previousActiveScript;
        return true;
    }

    if (lua_pcall(m_lua, 1, 0, 0) != LUA_OK)
    {
        const char* err = lua_tostring(m_lua, -1);
        GEN_LOG_ERROR(kLogCategory,
                      "[LuaScriptSystem] Script callback failed: %s",
                      (err != nullptr) ? err : "unknown Lua callback error");
        lua_pop(m_lua, 1);
        m_activeScriptEntity = previousActiveEntity;
        m_activeScript = previousActiveScript;
        return false;
    }

    m_activeScriptEntity = previousActiveEntity;
    m_activeScript = previousActiveScript;
    return true;
}

bool LuaScriptSystem::CallEventFunctionRef(i32 functionRef,
                                           ECS::Entity entity,
                                           const Gameplay::GameplayEvent& event,
                                           Gameplay::ScriptComponent::ScriptInstance* scriptContext)
{
    if (m_lua == nullptr || functionRef == kLuaNoRef)
    {
        return false;
    }

    lua_rawgeti(m_lua, LUA_REGISTRYINDEX, functionRef);
    if (lua_isfunction(m_lua, -1) == 0)
    {
        lua_pop(m_lua, 1);
        return false;
    }

    const ECS::Entity previousActiveEntity = m_activeScriptEntity;
    Gameplay::ScriptComponent::ScriptInstance* previousActiveScript = m_activeScript;
    m_activeScriptEntity = entity;
    m_activeScript = scriptContext;

    lua_pushinteger(m_lua, static_cast<lua_Integer>(PackEntity(entity)));

    lua_newtable(m_lua);
    lua_pushinteger(m_lua, static_cast<lua_Integer>(event.type.GetHash()));
    lua_setfield(m_lua, -2, "typeHash");

    const std::string eventName = LookupEventName(event.type.GetHash());
    lua_pushstring(m_lua, eventName.c_str());
    lua_setfield(m_lua, -2, "type");

    lua_pushinteger(m_lua, static_cast<lua_Integer>(PackEntity(event.source)));
    lua_setfield(m_lua, -2, "source");

    lua_pushinteger(m_lua, static_cast<lua_Integer>(PackEntity(event.target)));
    lua_setfield(m_lua, -2, "target");

    lua_newtable(m_lua);
    lua_pushnumber(m_lua, static_cast<lua_Number>(event.payload.x));
    lua_setfield(m_lua, -2, "x");
    lua_pushnumber(m_lua, static_cast<lua_Number>(event.payload.y));
    lua_setfield(m_lua, -2, "y");
    lua_pushnumber(m_lua, static_cast<lua_Number>(event.payload.z));
    lua_setfield(m_lua, -2, "z");
    lua_pushnumber(m_lua, static_cast<lua_Number>(event.payload.w));
    lua_setfield(m_lua, -2, "w");
    lua_setfield(m_lua, -2, "payload");

    if (lua_pcall(m_lua, 2, 0, 0) != LUA_OK)
    {
        const char* err = lua_tostring(m_lua, -1);
        GEN_LOG_ERROR(kLogCategory,
                      "[LuaScriptSystem] Script event callback failed: %s",
                      (err != nullptr) ? err : "unknown Lua callback error");
        lua_pop(m_lua, 1);
        m_activeScriptEntity = previousActiveEntity;
        m_activeScript = previousActiveScript;
        return false;
    }

    m_activeScriptEntity = previousActiveEntity;
    m_activeScript = previousActiveScript;
    return true;
}

u64 LuaScriptSystem::ReadScriptWriteToken(const std::string& path) const
{
    if (path.empty())
    {
        return 0;
    }

    std::error_code ec;
    const std::filesystem::path fsPath(path);
    if (!std::filesystem::exists(fsPath, ec))
    {
        return 0;
    }

    const auto writeTime = std::filesystem::last_write_time(fsPath, ec);
    if (ec)
    {
        return 0;
    }

    const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(writeTime.time_since_epoch()).count();
    return static_cast<u64>(nanos);
}

void LuaScriptSystem::CleanupMissingEntities(ECS::Registry& registry)
{
    for (auto it = m_seenEntities.begin(); it != m_seenEntities.end();)
    {
        const ECS::Entity entity = UnpackEntity(*it);
        if (!entity.IsValid() || !registry.IsAlive(entity))
        {
            it = m_seenEntities.erase(it);
            continue;
        }
        ++it;
    }
}

void LuaScriptSystem::RememberEventName(u64 hash, const char* name)
{
    if (hash == 0 || name == nullptr || name[0] == '\0')
    {
        return;
    }

    m_eventNameByHash[hash] = name;
}

std::string LuaScriptSystem::LookupEventName(u64 hash) const
{
    const auto it = m_eventNameByHash.find(hash);
    if (it != m_eventNameByHash.end())
    {
        return it->second;
    }

    return {};
}

u64 LuaScriptSystem::PackEntity(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

ECS::Entity LuaScriptSystem::UnpackEntity(u64 encoded)
{
    return ECS::Entity{
        static_cast<u32>(encoded & 0xFFFFFFFFull),
        static_cast<u32>((encoded >> 32u) & 0xFFFFFFFFull),
    };
}

LuaScriptSystem* LuaScriptSystem::GetSelf(lua_State* L)
{
    return static_cast<LuaScriptSystem*>(lua_touserdata(L, lua_upvalueindex(1)));
}

int LuaScriptSystem::Lua_Vec3(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    const f32 x = static_cast<f32>(luaL_optnumber(L, 1, 0.0));
    const f32 y = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
    const f32 z = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    self->PushVec3(L, x, y, z);
    return 1;
}

int LuaScriptSystem::Lua_Vec3Add(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr)
    {
        return 0;
    }

    f32 ax = 0.0f;
    f32 ay = 0.0f;
    f32 az = 0.0f;
    f32 bx = 0.0f;
    f32 by = 0.0f;
    f32 bz = 0.0f;
    if (!self->ReadVec3(L, 1, ax, ay, az) || !self->ReadVec3(L, 2, bx, by, bz))
    {
        lua_pushnil(L);
        return 1;
    }

    self->PushVec3(L, ax + bx, ay + by, az + bz);
    return 1;
}

int LuaScriptSystem::Lua_Vec3Sub(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr)
    {
        return 0;
    }

    f32 ax = 0.0f;
    f32 ay = 0.0f;
    f32 az = 0.0f;
    f32 bx = 0.0f;
    f32 by = 0.0f;
    f32 bz = 0.0f;
    if (!self->ReadVec3(L, 1, ax, ay, az) || !self->ReadVec3(L, 2, bx, by, bz))
    {
        lua_pushnil(L);
        return 1;
    }

    self->PushVec3(L, ax - bx, ay - by, az - bz);
    return 1;
}

int LuaScriptSystem::Lua_Vec3Mul(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr)
    {
        return 0;
    }

    f32 ax = 0.0f;
    f32 ay = 0.0f;
    f32 az = 0.0f;
    if (!self->ReadVec3(L, 1, ax, ay, az))
    {
        lua_pushnil(L);
        return 1;
    }

    if (lua_isnumber(L, 2) != 0)
    {
        const f32 scalar = static_cast<f32>(lua_tonumber(L, 2));
        self->PushVec3(L, ax * scalar, ay * scalar, az * scalar);
        return 1;
    }

    f32 bx = 0.0f;
    f32 by = 0.0f;
    f32 bz = 0.0f;
    if (!self->ReadVec3(L, 2, bx, by, bz))
    {
        lua_pushnil(L);
        return 1;
    }

    self->PushVec3(L, ax * bx, ay * by, az * bz);
    return 1;
}

int LuaScriptSystem::Lua_TransformSetPosition(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    if (!self->ReadVec3(L, ResolveArgIndex(L, 2), x, y, z))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::TransformComponent* tx = (registry != nullptr)
        ? registry->TryGetComponent<Scene::TransformComponent>(entity)
        : nullptr;
    if (tx == nullptr)
    {
        return 0;
    }

    tx->localPosition = Vec3(x, y, z);
    tx->dirty = true;
    return 0;
}

int LuaScriptSystem::Lua_TransformGetPosition(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::TransformComponent* tx = (registry != nullptr)
        ? registry->TryGetComponent<Scene::TransformComponent>(entity)
        : nullptr;
    if (tx == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    self->PushVec3(L, tx->localPosition.x, tx->localPosition.y, tx->localPosition.z);
    return 1;
}

int LuaScriptSystem::Lua_TransformTranslate(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    if (!self->ReadVec3(L, ResolveArgIndex(L, 2), x, y, z))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::TransformComponent* tx = (registry != nullptr)
        ? registry->TryGetComponent<Scene::TransformComponent>(entity)
        : nullptr;
    if (tx == nullptr)
    {
        return 0;
    }

    tx->localPosition = tx->localPosition + Vec3(x, y, z);
    tx->dirty = true;
    return 0;
}

int LuaScriptSystem::Lua_TransformSetScale(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    if (!self->ReadVec3(L, ResolveArgIndex(L, 2), x, y, z))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::TransformComponent* tx = (registry != nullptr)
        ? registry->TryGetComponent<Scene::TransformComponent>(entity)
        : nullptr;
    if (tx == nullptr)
    {
        return 0;
    }

    tx->localScale = Vec3(x, y, z);
    tx->dirty = true;
    return 0;
}

int LuaScriptSystem::Lua_TransformGetScale(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::TransformComponent* tx = (registry != nullptr)
        ? registry->TryGetComponent<Scene::TransformComponent>(entity)
        : nullptr;
    if (tx == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    self->PushVec3(L, tx->localScale.x, tx->localScale.y, tx->localScale.z);
    return 1;
}

int LuaScriptSystem::Lua_HealthModify(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const f32 delta = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), 0.0));
    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::HealthComponent* health = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::HealthComponent>(entity)
        : nullptr;
    if (health == nullptr)
    {
        return 0;
    }

    health->current = std::clamp(health->current + delta, 0.0f, health->max);
    return 0;
}

int LuaScriptSystem::Lua_HealthGet(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const Gameplay::HealthComponent* health = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::HealthComponent>(entity)
        : nullptr;
    if (health == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(health->current));
    lua_setfield(L, -2, "current");
    lua_pushnumber(L, static_cast<lua_Number>(health->max));
    lua_setfield(L, -2, "max");
    return 1;
}

int LuaScriptSystem::Lua_HealthSet(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::HealthComponent* health = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::HealthComponent>(entity)
        : nullptr;
    if (health == nullptr)
    {
        return 0;
    }

    const f32 value = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), health->current));
    health->current = std::clamp(value, 0.0f, health->max);
    return 0;
}

int LuaScriptSystem::Lua_CharacterControllerSetScriptDriven(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const bool scriptDriven = lua_toboolean(L, ResolveArgIndex(L, 2)) != 0;
    Gameplay::CharacterControllerComponent* controller = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::CharacterControllerComponent>(entity)
        : nullptr;
    if (controller == nullptr)
    {
        PendingControllerIntent& pending = self->m_pendingControllerIntents[PackEntity(entity)];
        pending.hasScriptDriven = true;
        pending.scriptDriven = scriptDriven;
        return 0;
    }

    controller->scriptDriven = scriptDriven;
    if (!controller->scriptDriven)
    {
        controller->scriptMoveForward = 0.0f;
        controller->scriptMoveRight = 0.0f;
        controller->scriptMoveInputSubmitted = false;
        controller->scriptJumpRequested = false;
    }

    return 0;
}

int LuaScriptSystem::Lua_CharacterControllerSetMoveInput(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const f32 moveForward = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), 0.0));
    const f32 moveRight = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 3), 0.0));
    Gameplay::CharacterControllerComponent* controller = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::CharacterControllerComponent>(entity)
        : nullptr;
    if (controller == nullptr)
    {
        PendingControllerIntent& pending = self->m_pendingControllerIntents[PackEntity(entity)];
        pending.hasMoveInput = true;
        pending.moveForward = moveForward;
        pending.moveRight = moveRight;
        return 0;
    }

    controller->scriptMoveForward = moveForward;
    controller->scriptMoveRight = moveRight;
    controller->scriptMoveInputSubmitted = true;
    return 0;
}

int LuaScriptSystem::Lua_CharacterControllerSetMoveSpeed(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const f32 moveSpeed = std::max(0.0f, static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), 0.0)));
    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::CharacterControllerComponent* controller = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::CharacterControllerComponent>(entity)
        : nullptr;
    if (controller == nullptr)
    {
        PendingControllerIntent& pending = self->m_pendingControllerIntents[PackEntity(entity)];
        pending.hasMoveSpeed = true;
        pending.moveSpeed = moveSpeed;
        return 0;
    }

    controller->moveSpeed = moveSpeed;
    return 0;
}

int LuaScriptSystem::Lua_CharacterControllerSetJumpImpulse(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const f32 jumpImpulse = std::max(0.0f, static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), 0.0)));
    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::CharacterControllerComponent* controller = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::CharacterControllerComponent>(entity)
        : nullptr;
    if (controller == nullptr)
    {
        PendingControllerIntent& pending = self->m_pendingControllerIntents[PackEntity(entity)];
        pending.hasJumpImpulse = true;
        pending.jumpImpulse = jumpImpulse;
        return 0;
    }

    controller->jumpVelocity = jumpImpulse;
    return 0;
}

int LuaScriptSystem::Lua_CharacterControllerJump(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::CharacterControllerComponent* controller = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::CharacterControllerComponent>(entity)
        : nullptr;
    if (controller == nullptr)
    {
        PendingControllerIntent& pending = self->m_pendingControllerIntents[PackEntity(entity)];
        pending.jumpRequested = true;
        return 0;
    }

    controller->scriptJumpRequested = true;
    return 0;
}

int LuaScriptSystem::Lua_AnimatorSetFloat(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        return 0;
    }

    const f32 value = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 3), 0.0));

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        return 0;
    }

    Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    if (parameter == nullptr)
    {
        return 0;
    }

    switch (parameter->type)
    {
        case Scene::AnimatorParameterType::Float:
            parameter->floatValue = value;
            break;
        case Scene::AnimatorParameterType::Int:
            parameter->intValue = static_cast<i32>(value);
            break;
        case Scene::AnimatorParameterType::Bool:
            parameter->boolValue = (value != 0.0f);
            break;
        case Scene::AnimatorParameterType::Trigger:
            parameter->triggerArmed = (value != 0.0f);
            break;
    }

    return 0;
}

int LuaScriptSystem::Lua_AnimatorSetInt(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        return 0;
    }

    const i32 value = static_cast<i32>(luaL_optinteger(L, ResolveArgIndex(L, 3), 0));

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        return 0;
    }

    Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    if (parameter == nullptr)
    {
        return 0;
    }

    switch (parameter->type)
    {
        case Scene::AnimatorParameterType::Float:
            parameter->floatValue = static_cast<f32>(value);
            break;
        case Scene::AnimatorParameterType::Int:
            parameter->intValue = value;
            break;
        case Scene::AnimatorParameterType::Bool:
            parameter->boolValue = (value != 0);
            break;
        case Scene::AnimatorParameterType::Trigger:
            parameter->triggerArmed = (value != 0);
            break;
    }

    return 0;
}

int LuaScriptSystem::Lua_AnimatorSetBool(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        return 0;
    }

    const bool value = (lua_toboolean(L, ResolveArgIndex(L, 3)) != 0);

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        return 0;
    }

    Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    if (parameter == nullptr)
    {
        return 0;
    }

    switch (parameter->type)
    {
        case Scene::AnimatorParameterType::Float:
            parameter->floatValue = value ? 1.0f : 0.0f;
            break;
        case Scene::AnimatorParameterType::Int:
            parameter->intValue = value ? 1 : 0;
            break;
        case Scene::AnimatorParameterType::Bool:
            parameter->boolValue = value;
            break;
        case Scene::AnimatorParameterType::Trigger:
            parameter->triggerArmed = value;
            break;
    }

    return 0;
}

int LuaScriptSystem::Lua_AnimatorSetTrigger(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        return 0;
    }

    Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    if (parameter == nullptr)
    {
        return 0;
    }

    if (parameter->type == Scene::AnimatorParameterType::Trigger)
    {
        parameter->triggerArmed = true;
    }
    else if (parameter->type == Scene::AnimatorParameterType::Bool)
    {
        parameter->boolValue = true;
    }

    return 0;
}

int LuaScriptSystem::Lua_AnimatorGetFloat(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    lua_pushnumber(L, static_cast<lua_Number>((parameter != nullptr) ? AnimatorParameterToFloat(*parameter) : 0.0f));
    return 1;
}

int LuaScriptSystem::Lua_AnimatorGetInt(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushinteger(L, 0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushinteger(L, 0);
        return 1;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        lua_pushinteger(L, 0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        lua_pushinteger(L, 0);
        return 1;
    }

    const Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    lua_pushinteger(L, static_cast<lua_Integer>((parameter != nullptr) ? AnimatorParameterToInt(*parameter) : 0));
    return 1;
}

int LuaScriptSystem::Lua_AnimatorGetBool(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string parameterName = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (parameterName.empty())
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    const Scene::AnimatorComponent* animator = (registry != nullptr)
        ? registry->TryGetComponent<Scene::AnimatorComponent>(entity)
        : nullptr;
    if (animator == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const Scene::AnimatorParameter* parameter = FindAnimatorParameter(*animator, parameterName);
    lua_pushboolean(L, (parameter != nullptr && AnimatorParameterToBool(*parameter)) ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_AnimatorApplyControllerFromPublic(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string key = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (key.empty())
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::ScriptComponent::ScriptInstance* script = ResolveScriptInstance(
        registry,
        entity,
        self->m_activeScript,
        self->m_activeScriptEntity);
    if (script == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const auto pathIt = script->publicAnimatorAssets.find(key);
    if (pathIt == script->publicAnimatorAssets.end() || pathIt->second.empty())
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string resolvedPath = ResolveScriptPathForRead(pathIt->second);
    const char* sourcePath = pathIt->second.c_str();
    if (!resolvedPath.empty())
    {
        sourcePath = resolvedPath.c_str();
    }

    if (sourcePath == nullptr || sourcePath[0] == '\0')
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    Scene::AnimatorComponent loadedAnimator{};
    if (!Scene::LoadAnimatorFromGanimator(sourcePath, loadedAnimator))
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    if (registry == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    Scene::AnimatorComponent* animator = registry->TryGetComponent<Scene::AnimatorComponent>(entity);
    if (animator == nullptr)
    {
        animator = &registry->AddComponent<Scene::AnimatorComponent>(entity);
    }

    *animator = loadedAnimator;

    lua_pushboolean(L, 1);
    return 1;
}

int LuaScriptSystem::Lua_ECSHasComponent(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string component = LuaValueToString(L, ResolveArgIndex(L, 2));
    ECS::Registry* registry = self->m_world->GetRegistry();
    if (registry == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    bool has = false;
    if (StringEqualsIgnoreCase(component, "Transform"))
    {
        has = registry->HasComponent<Scene::TransformComponent>(entity);
    }
    else if (StringEqualsIgnoreCase(component, "Health"))
    {
        has = registry->HasComponent<Gameplay::HealthComponent>(entity);
    }
    else if (StringEqualsIgnoreCase(component, "Script"))
    {
        has = registry->HasComponent<Gameplay::ScriptComponent>(entity);
    }

    lua_pushboolean(L, has ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_ECSGetComponent(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnil(L);
        return 1;
    }

    const std::string component = LuaValueToString(L, ResolveArgIndex(L, 2));
    ECS::Registry* registry = self->m_world->GetRegistry();
    if (registry == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    if (StringEqualsIgnoreCase(component, "Transform"))
    {
        const Scene::TransformComponent* tx = registry->TryGetComponent<Scene::TransformComponent>(entity);
        if (tx == nullptr)
        {
            lua_pushnil(L);
            return 1;
        }

        lua_newtable(L);
        self->PushVec3(L, tx->localPosition.x, tx->localPosition.y, tx->localPosition.z);
        lua_setfield(L, -2, "position");
        self->PushVec3(L, tx->localScale.x, tx->localScale.y, tx->localScale.z);
        lua_setfield(L, -2, "scale");
        return 1;
    }

    if (StringEqualsIgnoreCase(component, "Health"))
    {
        const Gameplay::HealthComponent* health = registry->TryGetComponent<Gameplay::HealthComponent>(entity);
        if (health == nullptr)
        {
            lua_pushnil(L);
            return 1;
        }

        lua_newtable(L);
        lua_pushnumber(L, static_cast<lua_Number>(health->current));
        lua_setfield(L, -2, "current");
        lua_pushnumber(L, static_cast<lua_Number>(health->max));
        lua_setfield(L, -2, "max");
        return 1;
    }

    lua_pushnil(L);
    return 1;
}

int LuaScriptSystem::Lua_ECSSetComponent(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string component = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (lua_istable(L, ResolveArgIndex(L, 3)) == 0)
    {
        return 0;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    if (registry == nullptr)
    {
        return 0;
    }

    if (StringEqualsIgnoreCase(component, "Transform"))
    {
        Scene::TransformComponent* tx = registry->TryGetComponent<Scene::TransformComponent>(entity);
        if (tx == nullptr)
        {
            return 0;
        }

        lua_getfield(L, ResolveArgIndex(L, 3), "position");
        if (lua_istable(L, -1) != 0)
        {
            f32 x = 0.0f;
            f32 y = 0.0f;
            f32 z = 0.0f;
            if (self->ReadVec3(L, lua_gettop(L), x, y, z))
            {
                tx->localPosition = Vec3(x, y, z);
                tx->dirty = true;
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, ResolveArgIndex(L, 3), "scale");
        if (lua_istable(L, -1) != 0)
        {
            f32 x = 0.0f;
            f32 y = 0.0f;
            f32 z = 0.0f;
            if (self->ReadVec3(L, lua_gettop(L), x, y, z))
            {
                tx->localScale = Vec3(x, y, z);
                tx->dirty = true;
            }
        }
        lua_pop(L, 1);
        return 0;
    }

    if (StringEqualsIgnoreCase(component, "Health"))
    {
        Gameplay::HealthComponent* health = registry->TryGetComponent<Gameplay::HealthComponent>(entity);
        if (health == nullptr)
        {
            return 0;
        }

        lua_getfield(L, ResolveArgIndex(L, 3), "current");
        if (lua_isnumber(L, -1) != 0)
        {
            health->current = static_cast<f32>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);

        lua_getfield(L, ResolveArgIndex(L, 3), "max");
        if (lua_isnumber(L, -1) != 0)
        {
            health->max = std::max(0.0f, static_cast<f32>(lua_tonumber(L, -1)));
        }
        lua_pop(L, 1);

        health->current = std::clamp(health->current, 0.0f, health->max);
    }

    return 0;
}

int LuaScriptSystem::Lua_InputIsPressed(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string actionName = LuaValueToString(L, ResolveArgIndex(L, 1));
    const Gameplay::InputActionState* action = self->m_world->InputActions().FindAction(StringId(actionName.c_str()));
    lua_pushboolean(L, (action != nullptr && action->IsPressed()) ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_InputIsHeld(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string actionName = LuaValueToString(L, ResolveArgIndex(L, 1));
    const Gameplay::InputActionState* action = self->m_world->InputActions().FindAction(StringId(actionName.c_str()));
    lua_pushboolean(L, (action != nullptr && action->IsHeld()) ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_InputGetValue(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const std::string actionName = LuaValueToString(L, ResolveArgIndex(L, 1));
    const Gameplay::InputActionState* action = self->m_world->InputActions().FindAction(StringId(actionName.c_str()));
    lua_pushnumber(L, static_cast<lua_Number>((action != nullptr) ? action->value : 0.0f));
    return 1;
}

int LuaScriptSystem::Lua_InputIsKeyDown(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string keyName = LuaValueToString(L, ResolveArgIndex(L, 1));
    const Platform::Key key = KeyFromName(keyName);
    if (key == Platform::Key::Unknown)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const Platform::Input* input = self->m_world->GetLastInput();
    lua_pushboolean(L, (input != nullptr && input->IsKeyDown(key)) ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_InputIsMouseDown(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushboolean(L, 0);
        return 1;
    }

    const std::string buttonName = LuaValueToString(L, ResolveArgIndex(L, 1));
    const Platform::MouseButton button = MouseButtonFromName(buttonName);

    const Platform::Input* input = self->m_world->GetLastInput();
    lua_pushboolean(L, (input != nullptr && input->IsMouseButtonDown(button)) ? 1 : 0);
    return 1;
}

int LuaScriptSystem::Lua_InputIsGamepadPressed(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self != nullptr && !self->m_gamepadLogIssued)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[LuaScriptSystem] Input:IsGamepadPressed is currently unavailable on this runtime backend");
        self->m_gamepadLogIssued = true;
    }

    (void)L;
    lua_pushboolean(L, 0);
    return 1;
}

int LuaScriptSystem::Lua_EventBusPublish(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    const std::string typeName = LuaValueToString(L, ResolveArgIndex(L, 1));
    if (typeName.empty())
    {
        return 0;
    }

    ECS::Entity target = ECS::Entity::Invalid();
    ECS::Entity source = ECS::Entity::Invalid();
    static_cast<void>(self->ReadEntityArg(L, ResolveArgIndex(L, 2), target));
    static_cast<void>(self->ReadEntityArg(L, ResolveArgIndex(L, 3), source));

    Gameplay::GameplayEvent evt{};
    evt.type = StringId(typeName.c_str());
    evt.target = target;
    evt.source = source;
    evt.payload.x = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 4), 0.0));
    evt.payload.y = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 5), 0.0));
    evt.payload.z = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 6), 0.0));
    evt.payload.w = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 7), 0.0));

    self->RememberEventName(evt.type.GetHash(), typeName.c_str());
    self->m_world->Events().PublishFrame(evt);
    return 0;
}

int LuaScriptSystem::Lua_WorldRaycast(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    f32 ox = 0.0f;
    f32 oy = 0.0f;
    f32 oz = 0.0f;
    f32 dx = 0.0f;
    f32 dy = 0.0f;
    f32 dz = 0.0f;
    if (!self->ReadVec3(L, ResolveArgIndex(L, 1), ox, oy, oz)
        || !self->ReadVec3(L, ResolveArgIndex(L, 2), dx, dy, dz))
    {
        lua_pushnil(L);
        return 1;
    }

    const f32 maxDistance = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 3), 1000.0));
    const lua_Integer maskArg = luaL_optinteger(
        L,
        ResolveArgIndex(L, 4),
        static_cast<lua_Integer>(0xFFFFFFFFu));

    ECS::Registry* registry = self->m_world->GetRegistry();
    if (registry == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    Physics::PhysicsQueryFilter filter{};
    filter.mask = static_cast<u32>(maskArg);
    Physics::RaycastHit hit{};
    const bool hasHit = Physics::Raycast(
        *registry,
        Ray(Vec3(ox, oy, oz), Vec3(dx, dy, dz).NormalizedSafe()),
        maxDistance,
        filter,
        hit);

    if (!hasHit)
    {
        lua_pushnil(L);
        return 1;
    }

    lua_newtable(L);
    lua_pushinteger(L, static_cast<lua_Integer>(PackEntity(hit.entity)));
    lua_setfield(L, -2, "entity");
    self->PushVec3(L, hit.point.x, hit.point.y, hit.point.z);
    lua_setfield(L, -2, "point");
    self->PushVec3(L, hit.normal.x, hit.normal.y, hit.normal.z);
    lua_setfield(L, -2, "normal");
    lua_pushnumber(L, static_cast<lua_Number>(hit.distance));
    lua_setfield(L, -2, "distance");
    return 1;
}

int LuaScriptSystem::Lua_WorldOverlapSphere(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    f32 cx = 0.0f;
    f32 cy = 0.0f;
    f32 cz = 0.0f;
    if (!self->ReadVec3(L, ResolveArgIndex(L, 1), cx, cy, cz))
    {
        lua_pushnil(L);
        return 1;
    }

    const f32 radius = static_cast<f32>(luaL_optnumber(L, ResolveArgIndex(L, 2), 1.0));

    ECS::Registry* registry = self->m_world->GetRegistry();
    if (registry == nullptr)
    {
        lua_pushnil(L);
        return 1;
    }

    Physics::PhysicsQueryFilter filter{};
    ECS::Entity hitEntity = ECS::Entity::Invalid();
    const bool hasOverlap = Physics::OverlapSphere(*registry, Vec3(cx, cy, cz), radius, filter, hitEntity);
    if (!hasOverlap)
    {
        lua_pushnil(L);
        return 1;
    }

    lua_pushinteger(L, static_cast<lua_Integer>(PackEntity(hitEntity)));
    return 1;
}

int LuaScriptSystem::Lua_ScriptGetNumber(lua_State* L)
{
    return Lua_ScriptGetPublicNumber(L);
}

int LuaScriptSystem::Lua_ScriptSetNumber(lua_State* L)
{
    return Lua_ScriptSetPublicNumber(L);
}

int LuaScriptSystem::Lua_ScriptGetPublicNumber(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const std::string key = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (key.empty())
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::ScriptComponent* scriptComponent = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::ScriptComponent>(entity)
        : nullptr;
    if (scriptComponent == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    Gameplay::ScriptComponent::ScriptInstance* script = nullptr;
    if (self->m_activeScript != nullptr && self->m_activeScriptEntity == entity)
    {
        script = self->m_activeScript;
    }
    else if (!scriptComponent->scripts.empty())
    {
        script = &scriptComponent->scripts[0];
    }

    if (script == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const auto it = script->numericState.find(key);
    lua_pushnumber(L, static_cast<lua_Number>((it != script->numericState.end()) ? it->second : 0.0));
    return 1;
}

int LuaScriptSystem::Lua_ScriptSetPublicNumber(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string key = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (key.empty())
    {
        return 0;
    }

    const f64 value = static_cast<f64>(luaL_optnumber(L, ResolveArgIndex(L, 3), 0.0));

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::ScriptComponent* scriptComponent = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::ScriptComponent>(entity)
        : nullptr;
    if (scriptComponent == nullptr)
    {
        return 0;
    }

    Gameplay::ScriptComponent::ScriptInstance* script = nullptr;
    if (self->m_activeScript != nullptr && self->m_activeScriptEntity == entity)
    {
        script = self->m_activeScript;
    }
    else if (!scriptComponent->scripts.empty())
    {
        script = &scriptComponent->scripts[0];
    }

    if (script == nullptr)
    {
        return 0;
    }

    script->numericState[key] = value;
    return 0;
}

int LuaScriptSystem::Lua_ScriptGetPrivateNumber(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const std::string key = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (key.empty())
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::ScriptComponent* scriptComponent = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::ScriptComponent>(entity)
        : nullptr;
    if (scriptComponent == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    Gameplay::ScriptComponent::ScriptInstance* script = nullptr;
    if (self->m_activeScript != nullptr && self->m_activeScriptEntity == entity)
    {
        script = self->m_activeScript;
    }
    else if (!scriptComponent->scripts.empty())
    {
        script = &scriptComponent->scripts[0];
    }

    if (script == nullptr)
    {
        lua_pushnumber(L, 0.0);
        return 1;
    }

    const auto it = script->privateNumericState.find(key);
    lua_pushnumber(L, static_cast<lua_Number>((it != script->privateNumericState.end()) ? it->second : 0.0));
    return 1;
}

int LuaScriptSystem::Lua_ScriptSetPrivateNumber(lua_State* L)
{
    LuaScriptSystem* self = GetSelf(L);
    if (self == nullptr || self->m_world == nullptr)
    {
        return 0;
    }

    ECS::Entity entity = ECS::Entity::Invalid();
    if (!self->ReadEntityArg(L, ResolveArgIndex(L, 1), entity))
    {
        return 0;
    }

    const std::string key = LuaValueToString(L, ResolveArgIndex(L, 2));
    if (key.empty())
    {
        return 0;
    }

    const f64 value = static_cast<f64>(luaL_optnumber(L, ResolveArgIndex(L, 3), 0.0));

    ECS::Registry* registry = self->m_world->GetRegistry();
    Gameplay::ScriptComponent* scriptComponent = (registry != nullptr)
        ? registry->TryGetComponent<Gameplay::ScriptComponent>(entity)
        : nullptr;
    if (scriptComponent == nullptr)
    {
        return 0;
    }

    Gameplay::ScriptComponent::ScriptInstance* script = nullptr;
    if (self->m_activeScript != nullptr && self->m_activeScriptEntity == entity)
    {
        script = self->m_activeScript;
    }
    else if (!scriptComponent->scripts.empty())
    {
        script = &scriptComponent->scripts[0];
    }

    if (script == nullptr)
    {
        return 0;
    }

    script->privateNumericState[key] = value;
    return 0;
}

int LuaScriptSystem::Lua_Hash(lua_State* L)
{
    const std::string value = LuaValueToString(L, 1);
    lua_pushinteger(L, static_cast<lua_Integer>(StringId(value.c_str()).GetHash()));
    return 1;
}

bool LuaScriptSystem::ReadEntityArg(lua_State* L, int argIndex, ECS::Entity& outEntity) const
{
    if (lua_isinteger(L, argIndex) == 0)
    {
        outEntity = ECS::Entity::Invalid();
        return false;
    }

    const auto encoded = static_cast<u64>(lua_tointeger(L, argIndex));
    outEntity = UnpackEntity(encoded);

    if (m_world == nullptr || m_world->GetRegistry() == nullptr || !m_world->GetRegistry()->IsAlive(outEntity))
    {
        return false;
    }

    return true;
}

void LuaScriptSystem::PushVec3(lua_State* L, f32 x, f32 y, f32 z) const
{
    lua_newtable(L);
    lua_pushnumber(L, static_cast<lua_Number>(x));
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, static_cast<lua_Number>(y));
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, static_cast<lua_Number>(z));
    lua_setfield(L, -2, "z");

    luaL_getmetatable(L, kVec3MetaName);
    lua_setmetatable(L, -2);
}

bool LuaScriptSystem::ReadVec3(lua_State* L, int index, f32& x, f32& y, f32& z) const
{
    if (lua_istable(L, index) == 0)
    {
        return false;
    }

    lua_getfield(L, index, "x");
    lua_getfield(L, index, "y");
    lua_getfield(L, index, "z");

    const bool ok = (lua_isnumber(L, -3) != 0) && (lua_isnumber(L, -2) != 0) && (lua_isnumber(L, -1) != 0);
    if (ok)
    {
        x = static_cast<f32>(lua_tonumber(L, -3));
        y = static_cast<f32>(lua_tonumber(L, -2));
        z = static_cast<f32>(lua_tonumber(L, -1));
    }

    lua_pop(L, 3);
    return ok;
}

} // namespace Genesis::Runtime
