---@class LevelProbe : ScriptInstance
-- On the Values layer: the value table and a cooked tile, then a value write and whether the
-- Walls layer re-tiled there (it does only with Runtime Rules on)
local LevelProbe = { properties = {} }

function LevelProbe:init()
    self.values = TilemapLayer(self.scene, self.entity)
    self.walls = TilemapLayer(self.scene, self.scene:findEntity("Walls"))
    self.decor = TilemapLayer(self.scene, self.scene:findEntity("Decor"))
    self.frames = 0
    RegisterEngineEvent(self, "onUpdate")
end

function LevelProbe:onUpdate()
    self.frames = self.frames + 1
    if self.frames == 5 then
        local names = {}
        for _, v in ipairs(self.values.valueTable) do names[#names + 1] = v.name .. ":" .. v.collision end
        Log.print("[gate] level-design values: " .. table.concat(names, ","))
        Log.print("[gate] level-design cooked tiles: walls=" .. #self.walls:getGeneratedTiles(3, 1) ..
                  " decor=" .. #self.decor:getGeneratedTiles(5, 5))
        self.before = #self.walls:getGeneratedTiles(9, 2)
        self.values:fillValue(8, 2, 10, 2, "Solid")
    elseif self.frames == 8 then
        Log.print("[gate] level-design retile at (9,2): " .. self.before .. " -> " .. #self.walls:getGeneratedTiles(9, 2))
    end
end

return LevelProbe
