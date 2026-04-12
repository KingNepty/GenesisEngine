-- Example gameplay script for Genesis Lua integration.

local DAMAGE_EVENT_HASH = Hash("DamageEvent")

function OnCreate(entity)
    CharacterController:SetScriptDriven(entity, true)
end

function OnUpdate(entity, dt)
    local inputForward = Input:Value("Move.Forward")
    local inputRight = Input:Value("Move.Right")
    local inputLengthSq = inputForward * inputForward + inputRight * inputRight

    if inputLengthSq > 1.0 then
        local invLength = 1.0 / math.sqrt(inputLengthSq)
        inputForward = inputForward * invLength
        inputRight = inputRight * invLength
    end

    CharacterController:SetMoveInput(entity, inputForward, inputRight)

    if Input:IsPressed("Jump") then
        CharacterController:Jump(entity)
    end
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
