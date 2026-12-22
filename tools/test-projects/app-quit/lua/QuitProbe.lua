-- main.cpp's quad: Back quits the game (Engine.quit); a touch logs "[quit] tap" once a run
---@class QuitProbe : ScriptInstance
local QuitProbe = { properties = {} }

function QuitProbe:init()
    self.tapped = false
    Log.print("[quit] script init")
    Engine.onBack = function(source)
        Log.print("[quit] back: Engine.quit")
        Engine.quit()
    end
    RegisterEngineEvent(self, "onUpdate")
end

function QuitProbe:onUpdate()
    if self.tapped then return end
    for i = 0, Input.getTouchCount() - 1 do
        if Input.getTouch(i).began then
            self.tapped = true
            Log.print("[quit] tap")
        end
    end
end

return QuitProbe
