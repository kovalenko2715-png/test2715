-- The minigame bundle's scene: its text is in no other bundle. data/blob.bin is in its bundle when
-- the project has it (the web check adds a large one, to see what a downloaded bundle costs there).
local Mini = {}

local BLOB = "asset://data/blob.bin"

function Mini:start()
    print("[bundles] mini scene: " .. tostring(File.readText("asset://data/mini.txt")) .. " (" .. BLOB .. ")")
    -- a slot write completes once it is in persistent storage (the web: after the IndexedDB sync,
    -- which also holds the downloaded bundle)
    SaveGame.write("mini", {played = true}, {onComplete = function(done, err)
        print("[bundles] saved " .. tostring(done) .. (err and (" " .. err.message) or ""))
    end})
end

return Mini
