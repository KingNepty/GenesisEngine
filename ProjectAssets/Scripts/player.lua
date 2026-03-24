-- Example gameplay script for Genesis Lua integration.

local DAMAGE_EVENT_HASH = Hash("DamageEvent")

function OnCreate(entity)
    Transform:SetPosition(entity, vec3(0, 2, 0))
    Script:SetNumber(entity, "speed", 4.0)
end

function OnUpdate(entity, dt)
    local speed = Script:GetNumber(entity, "speed")
    local velocity = vec3(0, 0, 0)

    if Input:IsPressed("Move.Forward") or Input:IsHeld("Move.Forward") then
        velocity.z = velocity.z - speed
    end

    if Input:IsPressed("Move.Right") or Input:IsHeld("Move.Right") then
        velocity.x = velocity.x + speed
    end

    Transform:Translate(entity, velocity * dt)
end

function OnEvent(entity, event)
    if event.typeHash == DAMAGE_EVENT_HASH then
        local amount = 0.0
        if event.payload ~= nil and event.payload.x ~= nil then
            amount = event.payload.x
        end
        Health:Modify(entity, -amount)
    end
end
