---@class VfxSmokeCheck : ScriptInstance
-- On the Visual Effect: it plays its effect (the reference blast) and fires its impact marker
local VfxSmokeCheck = { properties = {} }

function VfxSmokeCheck:init()
    self.fx = VisualEffect(self.scene, self.entity)
    self.reported = false
    self.fx:onMarker("impact", function(name)
        Log.print("[gate] vfx marker " .. name)
    end)
    RegisterEngineEvent(self, "onUpdate")
end

function VfxSmokeCheck:onUpdate()
    if self.reported or not self.fx.isPlaying or self.fx.time < 0.5 then return end
    self.reported = true
    Log.print(string.format("[gate] vfx playing, duration %.1f", self.fx.duration))
end

return VfxSmokeCheck
