---@class CrateCheck : ScriptInstance
-- On a crate: after 100 fixed steps it has fallen and rests on the Values collider's floor
local CrateCheck = { properties = { { name = "floorY", type = "float", default = 32 } } }

function CrateCheck:init()
    self.object = GameObject(self.scene, self.entity)
    self.startY = self.object.position.y
    self.steps = 0
    RegisterEngineEvent(self, "onFixedUpdate")
end

function CrateCheck:onFixedUpdate()
    self.steps = self.steps + 1
    if self.steps ~= 100 then return end
    local y = self.object.position.y
    if y < self.startY - 4 and y > self.floorY and y < self.floorY + 16 then
        Log.print("[gate] level-design crate rests on the values collider: " .. self.object.name)
    else
        Log.error(string.format("[gate] level-design crate %s at y=%.2f (start %.2f, floor %.2f): not resting on the floor",
                                self.object.name, y, self.startY, self.floorY))
    end
end

return CrateCheck
