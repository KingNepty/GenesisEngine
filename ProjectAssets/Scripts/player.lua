-- Example gameplay script for Genesis Lua integration.
--
-- Public: editable in Inspector.
-- Private: runtime-only script state.

local DAMAGE_EVENT_HASH = Hash("DamageEvent")
local MOVE_FORWARD_ACTION = "Move.Forward"
local MOVE_RIGHT_ACTION = "Move.Right"
local JUMP_ACTION = "Jump"
local SPEED_KEY = "speed"
local JUMP_IMPULSE_KEY = "jumpImpulse"
local LOCOMOTION_KEY = "locomotion"

local DEFAULT_SPEED = 5.0
local DEFAULT_JUMP_IMPULSE = 6.5
local PUBLIC_REFRESH_INTERVAL = 0.1
local ANIMATOR_RETRY_INTERVAL = 1.0
local ANIMATOR_SPEED_EPSILON = 0.01

local runtimeStateByEntity = {}

local function absf(v)
    if v < 0.0 then
        return -v
    end
    return v
end

local function getOrCreateRuntimeState(entity)
    local state = runtimeStateByEntity[entity]
    if state == nil then
        state = {
            speed = DEFAULT_SPEED,
            jumpImpulse = DEFAULT_JUMP_IMPULSE,
            publicRefreshTimer = 0.0,
            animatorApplied = false,
            animatorRetryTimer = 0.0,
            lastAnimatorSpeed = -1.0,
        }
        runtimeStateByEntity[entity] = state
    end
    return state
end

local function refreshPublicControllerValues(entity, state)
    local speed = Script:GetPublicNumber(entity, SPEED_KEY)
    if speed <= 0.0 then
        speed = DEFAULT_SPEED
    end

    local jumpImpulse = Script:GetPublicNumber(entity, JUMP_IMPULSE_KEY)
    if jumpImpulse < 0.0 then
        jumpImpulse = 0.0
    end

    if absf(speed - state.speed) > 0.0001 then
        state.speed = speed
        CharacterController:SetMoveSpeed(entity, speed)
    end

    if absf(jumpImpulse - state.jumpImpulse) > 0.0001 then
        state.jumpImpulse = jumpImpulse
        CharacterController:SetJumpImpulse(entity, jumpImpulse)
    end
end

local function tryApplyAnimatorController(entity, state)
    if state.animatorApplied then
        return
    end

    if state.animatorRetryTimer > 0.0 then
        return
    end

    local ok = Animator:ApplyControllerFromPublic(entity, LOCOMOTION_KEY)
    if ok then
        state.animatorApplied = true
    else
        state.animatorRetryTimer = ANIMATOR_RETRY_INTERVAL
    end
end

local PlayerScript = {
    Public = {
        speed = 5.0,
        jumpImpulse = 6.5,
    },
    PublicAnimators = {
        locomotion = "ProjectAssets/Characters/LinkAnimator.ganimator",
    },
    Private = {
        damageEventCount = 0.0,
    },
}

function PlayerScript.OnCreate(entity)
    local state = getOrCreateRuntimeState(entity)

    CharacterController:SetScriptDriven(entity, true)
    CharacterController:SetMoveSpeed(entity, state.speed)
    CharacterController:SetJumpImpulse(entity, state.jumpImpulse)

    state.publicRefreshTimer = 0.0
    state.animatorRetryTimer = 0.0
    state.lastAnimatorSpeed = -1.0

    tryApplyAnimatorController(entity, state)
end

function PlayerScript.OnUpdate(entity, dt)
    local state = getOrCreateRuntimeState(entity)

    if state.animatorRetryTimer > 0.0 then
        state.animatorRetryTimer = math.max(state.animatorRetryTimer - dt, 0.0)
    end

    tryApplyAnimatorController(entity, state)

    state.publicRefreshTimer = state.publicRefreshTimer - dt
    if state.publicRefreshTimer <= 0.0 then
        refreshPublicControllerValues(entity, state)
        state.publicRefreshTimer = PUBLIC_REFRESH_INTERVAL
    end

    local inputForward = Input:Value(MOVE_FORWARD_ACTION)
    local inputRight = Input:Value(MOVE_RIGHT_ACTION)
    local inputLengthSq = inputForward * inputForward + inputRight * inputRight
    local inputMagnitude = 0.0

    if inputLengthSq > 1.0 then
        local invLength = 1.0 / math.sqrt(inputLengthSq)
        inputForward = inputForward * invLength
        inputRight = inputRight * invLength
        inputMagnitude = 1.0
    elseif inputLengthSq > 0.0 then
        inputMagnitude = math.sqrt(inputLengthSq)
    end

    CharacterController:SetMoveInput(entity, inputForward, inputRight)

    local animatorSpeed = inputMagnitude * state.speed
    if absf(animatorSpeed - state.lastAnimatorSpeed) > ANIMATOR_SPEED_EPSILON then
        Animator:SetFloat(entity, "Speed", animatorSpeed)
        state.lastAnimatorSpeed = animatorSpeed
    end

    if Input:IsPressed(JUMP_ACTION) then
        CharacterController:Jump(entity)
    end
end

function PlayerScript.OnEvent(entity, event)
    if event.typeHash == DAMAGE_EVENT_HASH then
        local amount = 0.0
        if event.payload ~= nil and event.payload.x ~= nil then
            amount = event.payload.x
        end

        local eventCount = Script:GetPrivateNumber(entity, "damageEventCount")
        Script:SetPrivateNumber(entity, "damageEventCount", eventCount + 1.0)
        Health:Modify(entity, -amount)
    end
end

return PlayerScript
