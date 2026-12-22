-- The menu of a game whose minigame is a download-only bundle (docs/specs/content-bundles.md AC12):
-- it names every bundle it knows; when the minigame was in data://bundles/ at start it plays its
-- scene, else, when data/bundle-url.txt names a URL (the web check writes it), it downloads the
-- bundle into Bundles.directory, mounts it and plays its scene.
local Menu = {}

function Menu:start()
    for _, b in ipairs(Bundles.list()) do
        print("[bundles] bundle " .. b.name .. " " .. b.stamp .. " " .. b.source .. " " .. b.status)
    end
    local known = Bundles.get("minigame")
    if known and known.status == "active" then
        print("[bundles] the minigame was there at start")
        SceneManager.loadScene("Mini")
        return
    end
    local url = (File.readText("asset://data/bundle-url.txt") or ""):gsub("%s+$", "")
    if not url:match("^https?://") then return end
    local path = Bundles.directory .. "minigame.jbundle"
    Http.download(url, path, function(response)
        if not response.ok then
            print("[bundles] download failed: " .. tostring(response.error))
            return
        end
        Bundles.mount(path, {}, function(result, err)
            if err then
                print("[bundles] mount failed: " .. err.code .. ": " .. err.message)
                return
            end
            print("[bundles] mounted " .. table.concat(result.activated, ",") .. " scenes=" .. table.concat(result.scenes, ","))
            SceneManager.loadScene("Mini")
        end)
    end)
end

return Menu
