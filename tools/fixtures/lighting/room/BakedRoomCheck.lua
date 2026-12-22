---@class BakedRoomCheck : ScriptInstance
-- On the camera: logs once both Mixed lights are BAKED in the game (the scene's .lightbake loaded)
local BakedRoomCheck = { properties = {} }

local LIGHTS = { "Candle Light", "Spot Light" }

function BakedRoomCheck:init()
    self.frames = 0
    self.done = false
    RegisterEngineEvent(self, "onUpdate")
end

function BakedRoomCheck:onUpdate()
    if self.done then return end
    self.frames = self.frames + 1
    local baked, states = 0, {}
    for _, name in ipairs(LIGHTS) do
        local light = Light(self.scene, self.scene:findEntity(name))
        local state = light.bakeState
        states[#states + 1] = name .. "=" .. tostring(state)
        if LightBakeState ~= nil and state == LightBakeState.BAKED then baked = baked + 1 end
    end
    if baked == #LIGHTS then
        self.done = true
        Log.print("[gate] baked room: Candle Light and Spot Light are BAKED")
    elseif self.frames >= 90 then
        self.done = true
        Log.error("[gate] baked room: not baked after 90 frames: " .. table.concat(states, ", "))
    end
end

return BakedRoomCheck
