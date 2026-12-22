# Content bundles

How to split a game into parts that an installed game downloads and mounts: a minigame finished
after release, DLC, a fix of the menu or of a shared script, all without a store update
(docs/specs/content-bundles.md). Building the game itself is [shipping.md](shipping.md); agents:
`jasper://docs/shipping` (docs/mcp/guide/shipping.md), section "Content bundles".

## What a bundle is

A **bundle** is one or more scenes and everything those scenes use: their prefabs, materials,
textures, models, sounds, UI documents, fonts, data, the Lua scripts they run and the scripts
those require. The editor exports a bundle as one signed file per platform, `<name>-<platform>.jbundle`.
A built game that finds such a file in its bundles folder gains the bundle's scenes, assets and
scripts, or replaces what it already had with that newer build of the bundle.

- **`base`** is the bundle every project has without defining it: the start scene, the loading
  scene, every scene of Scenes In Build that no bundle names, and what belongs to the game as a
  whole (`main.lua` and what it requires, standalone prefabs, Always Include). It is always in the
  build, and its name is reserved. Updating the menu is exporting `base` again.
- **A bundle is self-contained.** It holds every file its scenes use, also when `base` or another
  bundle holds the same file. A mounted bundle needs nothing from any other bundle to run its
  scenes, only the player.
- **Shared files repeat on disk, not in memory.** Two bundles that use the same texture each carry
  a copy, so the download and the storage count it twice. At run time one copy serves every read
  (the newest, see [At start](#what-happens-at-start)), and it is loaded once.
- **Nothing changes without them.** A project with no bundle defined and no signing key builds
  exactly as before, and its game runs no bundle code beyond one check at start.

Hosting the files and downloading them is the game's job: any static file host works, and
`Http.download` writes them where the game reads them.

## Defining bundles

**Build Settings > Bundles** (the tab beside Build Profiles) lists the project's bundles with
`base` first. Each row shows its scenes, an estimate of its size and whether the build ships it
(**in build** or **download only**). Type a name and press **Add Bundle**; a row's context menu has
**Duplicate**, **Rename** and **Delete** (`base` has none: it has no file). Every edit is one undo
step. Each bundle is a file in `EditorSettings/Bundles/<name>.bundle`, committed with the project.

The fields of the selected bundle:

| Field | What it holds |
|---|---|
| **Scenes** | Scenes of Scenes In Build, picked with **Add Scene...**. A scene belongs to one bundle; the list says which bundle holds the others, and the start and loading scenes stay in `base`. Removing a scene from a bundle gives it back to `base`. A child scene of a bundle's scene goes with that bundle. |
| **Extra Paths** | Project-relative globs (`*` within a folder, `**` across folders) of files the scenes do not reach that the bundle must hold: files a script loads by a path built at run time. `base`'s are Project Settings > Player > Always Include. |
| **Include In Build** | On: player builds ship the bundle inside the game. Off (**download only**): the game gets it as a file. `base` is always in the build. |
| **Key** | **Project** (the default) or **Own**: see [Content protection](#content-protection). `base` is always Project. |
| **Data** | String keys and values the game reads before and after it mounts the bundle (`Bundles.list()`, `Bundles.info(path)`, the rows of `Bundles.compare`): a title for the download menu, a price id, an icon name. |

A name is 1 to 64 lowercase letters, digits, `-` and `_`. It is the bundle's identity on players'
devices: renaming an exported bundle makes a new bundle there, beside the old one.

Duplicate copies every field but the scenes (a scene belongs to one bundle).

Below the fields, **Contents** shows the number of files and their size, and **Show Files** lists
each file with **Size**, **Why** (what reached it: "Texture in scenes/Racing.scene", "literal in
shared/Cosmetics.lua:120") and **Also In** (the other bundles that hold it). The sizes are the
source files': the export cooks and compresses them, so a `.jbundle` is usually smaller.
**Warnings** lists what stops the export (red) and what the export will warn about, each opening
the file at its line.

Scenes In Build stays the list of every scene the game has: never take a scene out of the build
to make it a download, put it in a bundle.

## What the editor puts in a bundle

The editor computes a bundle's contents from its scenes; nothing is listed by hand but Extra
Paths. From each scene: the cooked scene and its child scenes, the prefabs it places and the ones
its script properties name, every reference the asset index records (materials, textures,
models, audio, UI documents, stylesheets, fonts, data assets, ...), and the Lua module or file a
String property of its scripts names (`config: games.b.Config`). From each Lua script reached:
its `require`s, every string literal that names an existing file or, with a dot, an existing
module (`{door = "duo.objects.Door"}` then `require(types[t])`), and the paths it builds in code
(below). Then the same from every file reached, until nothing new is found. Shader variants are
the ones the bundle's scenes need; `base` adds the project's additions and the warm-up list.

The input actions and the audio mixer that Project Settings name are in every bundle, with a copy
of the project settings, so the settings a bundle was exported with always find their files.

Files no bundle reaches follow Asset Stripping: with **Ship All Assets** they go to `base`; with
**Referenced Only** they ship nowhere, except the files that mode never strips (Lua, data files,
files of no asset type such as an OBJ's `.mtl`), which stay in `base`. So under Ship All Assets,
every model, texture or sound a minigame loads by a path the analysis cannot see stays in the
build, and so does every file nothing uses: to make the build smaller with bundles, use
Referenced Only, and give each bundle the files its code loads by a built path (Extra Paths). Exclude From Build applies to every bundle and wins: a file a bundle needs
that Exclude From Build names stops the export (`E-BUNDLE-EXCLUDED`). With a Build Profile, its
Scene List and exclusions apply first, and a bundle scene the profile leaves out is not exported
for it.

### Paths built in Lua

A path a script builds in code becomes a pattern, with `*` for each part known only at run time,
and the bundle holds every existing file the pattern matches:

| In the script | The bundle holds |
|---|---|
| `"Models/Hats/" .. name .. ".glb"` | `Models/Hats/*.glb` |
| `string.format("Audio/Music/%s.ogg", id)` (also `fmt:format(...)`, `("..."):format(...)`) | `Audio/Music/*.ogg` |
| `local SFX = "Audio/Sfx/"` then `SFX .. "Coin.mp3"` | `Audio/Sfx/Coin.mp3` (a constant is a fixed part) |
| `local P = { hats = "Hats/" }` then `P.hats .. n` | `Hats/*` |
| `DIR .. (big and "A.png" or "B.png")` | `DIR/A.png` and `DIR/B.png` |
| `require("games." .. id)` | `games/*.lua`, from the Lua folder |
| `'url("/ui/' .. n .. '.png")'` | `/ui/*.png` |

A constant is a local never assigned after its declaration, a global assigned once in the file,
or a field of such a local's table constructor that the file never assigns. Only strings that read
as paths count: no `"Score: " .. n`, `"%d / %d"` or `n .. "px"`. A string is a path when it starts
with `asset://` or `lua://`, ends with a known asset or script extension, or has a literal folder
name followed by `/`.

The analysis does not follow values from function calls (other than `string.format`), function
parameters, loop variables, locals assigned again after their declaration, tables passed around,
or where a value goes after it is built. A path built from such values that has no fixed folder
and no fixed file name besides its extension would match every file, so it matches none and the
bundle warns **`W-BUNDLE-PATH-UNRESOLVED`** with the script and the line, once per place:

```lua
local function load(folder, name)
    return Texture(folder .. name .. ".png")     -- W-BUNDLE-PATH-UNRESOLVED: nothing fixed but ".png"
end
```

Fix it by writing a fixed folder into the path (`"Textures/Hats/" .. name .. ".png"`), or add the
files to the bundle's **Extra Paths** (`assets/Textures/Hats/**`).

### String Tables

A scene lists the String Tables its texts come from: **Scene Settings > Localization > String
Tables** (`set_scene_settings` `string_tables` for agents). A bundle holds the tables its scenes
list, plus every table whose keys the bundle's UI documents, Text components and Lua string
literals name (`<namespace>.<key>`, and the Default Table for a key with no namespace), with their
translations. It holds no other table: exporting a minigame does not carry the menu's texts.
A scene that lists a table the project no longer has stops the export
(`E-BUNDLE-STRING-TABLE-MISSING`). The languages, the default language, the Default Table and the
fonts are project settings and travel as the other settings do.

## Signing

Every bundle is signed, and a release player mounts only bundles signed with a key its build
lists. Before the first export, open **Build Settings > Bundles**, select any bundle and press
**Signing > Create Key...**:

- The **public key** joins `EditorSettings/BundleSigning.yaml`, which you commit. Every player build
  carries every key listed there.
- The **secret key file** is written outside the project (the dialog proposes
  `bundle-keys/<project folder>.jbkey` in the editor's user folder; Browse picks another place;
  a file inside the project is refused). It holds the signing keys' secrets and the project's
  content keys (the first one is made with the first signing key; [Protect Content](#content-protection)
  encrypts with it). It is never written into the project or a build and never logged; the project
  lists the content keys by id only.
- The editor finds the secret key file through the environment variable
  `JASPER_BUNDLE_SIGNING_KEY` (a path), else the per-user setting Create Key writes
  (`.jasperengine/user/build.yaml`). Set the variable on build machines and in CI. The **Secret Key
  File** row shows which one is in use.
- `jasperengine-editor bundle create-key --project P [--secret F]` does the same from a shell.

The Signing section shows the **Signing Key** (its fingerprint), the **Secret Key File** and where
it is read from, the current **Content Key** (by id; no key is ever shown), and once there are
several, **Sign With** (the key that signs exports), a Content Key selector and the **Listed Keys**
with **Remove** each. Every change of the list is one undo step.

**A player build turns bundles on only when the project has a signing key**: it then ships
`bundles/index.json` with the public keys. A game built before the key existed never mounts a
bundle, so create the key before you build the game you release.

**Back up the secret key file.** Losing it means games already installed can never accept another
bundle (nor open one, with Protect Content) until an app update ships a new key.

**Rotation.** A game accepts only the keys it was built with: a bundle or catalog signed with a
newer key is refused by every game installed before that key was listed (`bad_signature`). So a
new key goes in two steps:

1. **Create Key...** on a project that has a key is a rotation. The dialog says what it means, and
   **Sign with the new key now** is off: the new key is listed, so every game built from now on
   accepts it, and exports keep being signed with the old one. Ship an app update built after
   that.
2. Once players have that update, choose the new key in **Sign With**. Games that never updated
   refuse what it signs from then on.

**Create Content Key...** does the same for the content key of Protect Content (**Make it the
current content key now**, off by default, then the Content Key selector): a protected build
carries every listed content key, so bundles encrypted under an older one keep opening.
**Remove** drops a key from the games built from then on; games already installed keep it, and the
key in use (the signing one, the current content key) cannot be removed. From a shell:

```
jasperengine-editor bundle create-key --project P --rotate --keep-signing     # list a new signing key, keep signing with the old one
jasperengine-editor bundle create-key --project P --content --rotate --keep-signing
jasperengine-editor bundle remove-key <id> --project P
```

`--rotate` without `--keep-signing` signs (or encrypts) with the new key at once. The secret key
file keeps every key Create Key added.

## Exporting a bundle

Select the bundle and a platform in Build Settings and press **Build Bundle** (the window's Build
button becomes it while a bundle is selected). From a shell:

```
jasperengine-editor build --project MyGame --platform android --bundle minigame-n --out dist/android
jasperengine-editor build --project MyGame --platform linux --backend vulkan --bundle all --out dist/linux-vulkan
```

`--bundle all` exports `base` and every bundle. Agents: `build_project {bundle, platform}`.

An export writes into the output folder (Build Settings: the player's output folder with
`-bundles` added, `<output>-bundles`):

| File | What it is |
|---|---|
| `<name>-<platform>[-<backend>].jbundle` | The bundle. The backend is in the name only where the platform has several: `minigame-n-android.jbundle`, `minigame-n-web.jbundle`, `minigame-n-ios.jbundle`, `minigame-n-windows-d3d11.jbundle`, `minigame-n-linux-glcore.jbundle`, `minigame-n-linux-vulkan.jbundle`, `minigame-n-macos-metal.jbundle`. A platform's first backend is used when none is named (Windows d3d11, Linux glcore, macOS metal), and named in the file all the same. |
| `bundles-<platform>[-<backend>].jcatalog` | The **catalog**: one entry per bundle exported into this folder for that target, replaced when the bundle is exported again, the others kept. It is signed with the project's key. |
| `<name>-<platform>[-<backend>].report.json` | The export report (below). |

A bundle is exported for one platform and one graphics backend: a Windows game that runs Vulkan
and D3D11 players needs a file of each. Each file of a bundle is stored compressed with
Zstandard, except files compressing saves less than 5% of (cooked textures, Ogg, MP3, PNG, video)
and files read in ranges (video, streamed sounds).

**The build stamp.** Every export has a build stamp, the time of the export in UTC seconds, the
same for every bundle of one export. On a device the higher stamp wins. `--stamp <n>` or the
environment variable `SOURCE_DATE_EPOCH` sets it: two exports of an unchanged project with the same
stamp give the same bytes. An export from an old checkout gets a new stamp and wins over what is
installed, so always export from the project as it is now; `bundle check` (below) shows what would
win before you upload.

**The export report** (`.report.json`, and the result of `build --bundle` and `build_project`)
gives the download size, the unpacked size, the bytes also held by other bundles, the categories
and largest files as the Build Report gives them, every packed file with its stored and unpacked
size and method, every source file with why it is in the bundle and which other bundles hold it,
the warnings, and the line of what the Lua compatibility check cannot see
([Compatibility](#compatibility-between-bundles)). The project's Download Budget applies to each
bundle (`W-BUILD-OVER-BUDGET`).

**Export checks.** An export fails, naming the cause and the fix, when the project has no signing
key, a scene is in two bundles, a bundle scene is not in Scenes In Build or is the start or
loading scene, a scene references a missing asset, or a file the bundle needs is excluded from the
build. It warns `W-BUNDLE-PATH-UNRESOLVED` and `W-BUNDLE-CPP-SCRIPT` (a bundle scene uses a C++
script: the bundle then mounts only on players built with that class).

**Inspecting files.**

```
jasperengine-editor bundle info minigame-n-android.jbundle --project MyGame [--extract DIR]
jasperengine-editor bundle info bundles-android.jcatalog --project MyGame
jasperengine-editor bundle check new/base-android.jbundle new/minigame-n-android.jbundle --base path/to/game-build --project MyGame
```

`bundle info` prints a bundle's or a catalog's envelope, manifest summary or entries, and checks
its signature against the project's keys. `bundle check` runs a player's resolution over the
files (and, with `--base`, the bundles a build folder embeds): the active build of each name,
every bundle's status, which bundle serves each path several hold, and every Lua break with its
reason. It assumes a player with every module and C++ script class. Run it on the files you are
about to upload together with what players have. `python3 tools/jpak.py list <file>.jbundle`
lists an unencrypted bundle's files.

## What a game build ships

With a signing key, a player build (prebuilt or Compile, and a source export) ships `base` and
every **Include In Build** bundle. Their files are stored once, in the layout of a build without
bundles (loose files, or `content.jpak` with Pack Content and on the web; on Android the APK's
assets or the App Bundle's `game_content` pack), with one manifest per bundle beside them
(`bundles/<name>.json`) and `bundles/index.json`. The files that only a download-only bundle holds
do not ship. `content-manifest.json` and its checks cover what ships, as before.

A project that defines bundles but has no signing key builds as if it had none: every scene ships.

**The `bundles` player module.** The code that mounts bundles (and reads protected content) is an
engine module of its own. A build includes it when the project has a bundle signing key or Protect
Content (Strip Engine Code says so: `module: bundles` with the reason). The `full`, `ui` and `core`
prebuilt players carry it, and so do **`lite2d-bundles` and `lite3d-bundles`**, the lite players
with the module: a 2D or light 3D game with bundles takes one of those, about 685 KiB more than
`lite2d` or `lite3d` (measured on the Linux glcore release player: `lite2d-bundles` 37,258,584
bytes, `lite2d` 36,556,792; `lite3d-bundles` 38,722,456, `lite3d` 38,020,584). `lite2d` and
`lite3d` themselves do not carry it. When the lite runtime with the module is not installed, the
build takes the smallest installed player that has the module and the project's other modules
(`core`, 50,873,224 bytes: about 13.6 MB more) and warns `W-PLAYER-VARIANT` naming the runtime to
install. A player without the module answers `not_available` from every `Bundles` call.

The download flow itself does not make a game larger: `Http` requests and downloads, `Bundles` and
`SaveGame` are reviewed shader neutral (docs/specs/S34-player-size.md D5), so a game that downloads
and mounts its bundles keeps a lite player. Only `Http.getTexture` and a response's `textureData`
(an image from a URL put on something drawn, whose filled texture slot can select another shader
variant) need the runtime shader compiler, and with it `core` or larger. A mounted bundle's scenes
use the shader variants their bundle ships, cooked as a build's scenes are; one that no bundle holds
takes the nearest shipped variant with a warning on a player without the compiler.

## Hosting

Upload, for each platform (and backend) you ship, the `.jbundle` files and the `.jcatalog` of that
folder to any static file host or CDN, side by side. The engine does not need a server of its own:
the game downloads the catalog, compares it with what it has, and downloads the files it wants.
Your server decides who gets what: serve a catalog per app version (see
[Engine compatibility](#engine-compatibility)), and for bundles with their own key, the key to
players entitled to it.

A bundle whose Key is Own also gets a `<file>.jbundle.key` in the output folder: that is its key.
Never upload it beside the bundle; give it to your server, which hands it to entitled players.

Export every bundle of one platform into the same folder so its catalog lists them all. Exporting
into a folder whose catalog the project's keys do not verify replaces that catalog
(`W-BUNDLE-CATALOG-REPLACED`).

## The game side

The `Bundles` table (C++: `jasperengine::Bundles`, `engine/core/bundle/Bundles.h`):

| Call | Returns |
|---|---|
| `Bundles.directory` | `"data://bundles/"`: where bundle files go |
| `Bundles.list()` | every bundle the game knows (built in, or a file of the directory), the newest build of a name first: `name`, `stamp`, `version`, `source` (`"embedded"` or `"file"`), `path`, `status`, `data`, `scenes` (names), `privateModules`, `reason` |
| `Bundles.get(name)` | the one of that name in use, else the newest the game knows; `nil` when none |
| `Bundles.info(path)` | a file of `data://` read without mounting it: `name`, `stamp`, `version`, `platform`, `shaderLanguage`, `data`, `scenes`, `downloadSize`, `unpackedSize`, `locked`, `compatible`, `reason` |
| `Bundles.compare(catalog)` | the catalog file's bytes, or a `data://` path to it, compared with what is installed: one row per bundle (below) |
| `Bundles.mount(path [, options] [, callback])` | verifies a file of the directory off the main thread, mounts it, then calls `callback(result, err)` on the main thread |
| `Bundles.unlock(name, key [, options] [, callback])` | gives a locked bundle its key and mounts it; `options` are `remember` and `apply` |
| `Bundles.forget(name)` | deletes a remembered key |
| `Bundles.remove(name)` | deletes the files of that name now on the device (a mounted one stays in use until the game ends) |
| `Bundles.enable(name)` | a bundle startup protection disabled goes back on probation, from the next start |
| `Bundles.markHealthy()` | this start is healthy now (see [Startup protection](#startup-protection)) |

A call that fails returns `nil` and an error table `{code, message}`; the message names the fix.
`mount`'s `options` are `apply` (`"next_start"` or `"when_mounted"`; default: Apply Updates),
`key` and `remember`. Its result has `name`, `stamp`, `status`, `activated` (bundles that became
active), `scenes` (the scenes it made loadable) and `waitingForRestart` (bundles used from the next
start), and under When Mounted ([Updating content](#updating-content)) `reloaded` and
`failedToReload` (Lua files: `path`, `instances`, `warnings`, `error`), `replaced` (files now read
from the newer copy), `settingsWaitingForRestart`, `stopped` and `kept` (bundles the new content
refuses: `name`, `stamp`, `reason`, `runningScenes`). A game built without a signing key, or a
player without the `bundles` module, answers every call with `not_available`, and `Bundles.list()`
is empty.

### A complete download menu

The script below runs in the menu scene. It downloads the catalog from your host, updates the
bundles the device has, and downloads a minigame when the player picks it, with progress and an
answer for every outcome. The download, the mount and the scene load are the calls the engine's
end-to-end test runs in a real player.

```lua
---@class BundleMenu : ScriptInstance
local BundleMenu = {
    properties = {
        -- one catalog per platform; the bundle files sit beside it
        { name = "catalogUrl", displayName = "Catalog URL", type = "string",
          default = "https://cdn.example.com/mygame/android/bundles-android.jcatalog" },
        -- your server's answer for a bundle with its own key: the key as text, to players entitled to it
        { name = "keyUrl", displayName = "Key URL", type = "string",
          default = "https://api.example.com/mygame/bundle-key?name=" },
    }
}

local function folderOf(url) return url:match("^(.*/)") end

function BundleMenu:init()
    self.rows = {}          -- the catalog's rows, by bundle name
    self.progress = nil     -- 0..1 while a download runs
    self.message = ""       -- what the menu shows the player
end

function BundleMenu:start()
    -- the menu is up: the bundles that started with it are healthy (startup protection)
    Bundles.markHealthy()
    self:checkCatalog()
end

-- 1. Ask the host what exists. Offline, the game plays with what it has.
function BundleMenu:checkCatalog()
    -- your server may answer per app version: ?app=1.4.0
    local url = self.catalogUrl .. "?app=" .. System.getAppVersion()
    Http.get(url, {responseType = "binary", owner = self}, function(res)
        if not res.ok then
            Log.warn("catalog: " .. res.error)
            return
        end
        local rows, err = Bundles.compare(res.body)
        if not rows then
            -- bad_signature: not signed by a key this build knows; wrong_platform: another platform's catalog
            Log.warn("catalog refused: " .. err.code .. ": " .. err.message)
            return
        end
        for _, row in ipairs(rows) do
            self.rows[row.name] = row
            if row.status == "update_available" then
                self:download(row)                    -- a newer build of something installed
            elseif row.installedStatus == "locked" then
                self:unlock(row.name)                 -- downloaded earlier, waiting for its key
            elseif row.status == "incompatible" or row.status == "installed_unusable" then
                -- incompatible: row.code is needs_app_update (update the app) or wrong_platform;
                -- installed_unusable: this build is here and refused (row.code is its status)
                Log.print(row.name .. ": " .. row.reason)
            end
            -- not_installed: offered in the menu (row.data has its Data rows);
            -- up_to_date, installed_newer: nothing to do;
            -- disabled: this build failed to start twice here: do not download it again
        end
    end)
end

-- 2. Download one bundle to the row's path (one file per build: the build in use is never
--    overwritten, and stays until the new one has started well) and mount it.
function BundleMenu:download(row, onMounted)
    self.progress = 0
    Http.download(folderOf(self.catalogUrl) .. row.file, row.path, {
        owner = self,
        -- a request's default timeout (Http.timeout, 30 s) is for the whole download: a 40 MB
        -- minigame on a slow link needs longer. No limit, and a broken download resumes next time
        timeout = 0, resume = true, keepPartial = true, expectedSha256 = row.sha256,
        onProgress = function(req, received, total)
            if total > 0 then self.progress = received / total end
        end,
    }, function(res)
        self.progress = nil
        if not res.ok then
            self.message = "Download failed: " .. res.error
            return
        end
        Bundles.mount(row.path, {}, function(result, err)
            if err and err.code == "locked" then
                self:unlock(row.name, onMounted)      -- a bundle with its own key
                return
            elseif err then
                self:mountFailed(row, err)
                return
            end
            if result.status == "pending_restart" then
                self.message = row.name .. " is updated from the next start"
            end
            if onMounted then onMounted(result) end
        end)
    end)
end

-- a bundle with its own key: ask your server, then give the key to the game
function BundleMenu:unlock(name, onMounted)
    Http.get(self.keyUrl .. name, {owner = self}, function(res)
        if not res.ok then
            self.message = name .. " is locked: " .. res.error
            return
        end
        -- without remember the key is never written: the bundle is locked again at the next
        -- start and checkCatalog asks for it again (installedStatus "locked")
        local result, err = Bundles.unlock(name, res.body)
        if not result then
            self.message = name .. ": " .. err.message        -- bad_key: ask the server again
            return
        end
        if onMounted then onMounted(result) end
    end)
end

function BundleMenu:mountFailed(row, err)
    if err.code == "needs_app_update" or err.code == "wrong_platform" then
        self.message = "Update the game to play " .. row.name
    elseif err.code == "restart_required" then
        self.message = row.name .. " is ready from the next start"
    elseif err.code == "needs_update" then
        self.message = row.name .. " needs a newer version: try again later"
    elseif err.code == "bad_signature" or err.code == "corrupt" then
        Bundles.remove(row.name)                   -- a damaged download: the file is deleted
        self.message = "The download was damaged, try again later"
    else
        self.message = err.message
    end
    Log.warn("mount " .. row.name .. ": " .. err.code .. ": " .. err.message)
end

-- 3. The menu's button for a minigame: play it, downloading it first when needed.
function BundleMenu:play(bundleName, sceneName)
    local installed = Bundles.get(bundleName)
    if installed and installed.status == "active" then
        SceneManager.loadScene(sceneName)
        return
    end
    local row = self.rows[bundleName]
    if not row or row.status == "incompatible" or row.status == "disabled" or row.status == "installed_unusable" then
        self.message = bundleName .. " is not available"
        return
    end
    self:download(row, function(result)
        SceneManager.loadScene(sceneName)
    end)
end

return BundleMenu
```

`Bundles.mount` takes only files directly in `Bundles.directory` with the `.jbundle` extension
(`not_in_bundle_directory` otherwise). Pass `expectedSha256 = row.sha256` to `Http.download`
to check the entire `<path>.part` against the catalog before the rename. The engine reads the file
in chunks, including any resumed bytes. On a mismatch, `res.errorCode` is `"checksum"` and the
engine discards the partial file even with `keepPartial`. Always download to the row's `path`
(`data://bundles/<name>-<stamp>.jbundle`, one file per build): it never overwrites the file in use,
and the earlier file is what [startup protection](#startup-protection) falls back to. The key a
server gives for `Bundles.unlock` is the 64 hex digits of the `.jbundle.key` file the export wrote
([Content protection](#content-protection)).

### Statuses and error codes

The status of a bundle (`Bundles.list()`, `Bundles.get`, a mount's result), and the error codes a
call returns:

| Code | What it means | What the game does |
|---|---|---|
| `active` | In use: its scenes load and its files are read. | Nothing. |
| `superseded` | Another build of its name is active: a newer one, or this file is older than what is in use. | A healthy start retires files replaced by a newer download or by an equal or newer built-in copy. |
| `pending_restart` | Mounted while the game runs as a newer build of an active bundle: it takes part from the next start. | Tell the player the update applies at the next start, or carry on. |
| `disabled` | Startup protection turned this build off after two failed starts; the build before it runs. | Download a newer build, or `Bundles.enable(name)` to retry it. `Bundles.compare` reports that build as `disabled`, so the game does not download it again. |
| `locked` | Its key is its own and has not been given. | Get the key from your server, then `Bundles.unlock(name, key)`. |
| `needs_update` | A single-copy module it uses changed incompatibly in a newer bundle ([Compatibility](#compatibility-between-bundles)), or it was exported by an editor of an older content format. The reason names the module and what is missing. | Download a newer build of it. |
| `needs_app_update` | The player cannot run it: a newer content format, a player module this player leaves out, a C++ script class it does not have. | Ask the player to update the app; do not download it again. |
| `wrong_platform` | Exported for another platform, graphics backend or texture format. | Download the file of this platform; check the catalog URL. |
| `bad_signature` | Not signed, changed since it was signed, or signed by a key this build does not list. | `Bundles.remove(name)` (the file is not in use, so it is deleted at once) and download it again; if it stays, the file on the host was signed with another key. |
| `bad_key` | The key given to `Bundles.unlock` or `mount` does not open it. | Ask your server again. |
| `corrupt` | A file of it failed its check when it was read, or it cannot be read. The reason names the file. | `Bundles.remove(name)` (a mounted bundle stays in use until the game ends), then download it again after the next start. |
| `restart_required` (error only) | A mount while the game runs could not take effect now: the bundle needs a newer copy of a single-copy module than the running one, or a When Mounted mount found no moment without a load in flight within 20 seconds (the message names what was loading). It takes part from the next start. | Tell the player to restart. |
| `not_in_bundle_directory` (error only) | The path is not a `.jbundle` file directly in `Bundles.directory` (`info` and `compare`: not a `data://` path), or no file of that name is there (`remove`, `unlock`). | Download into `Bundles.directory`. |
| `not_available` (error only) | The game has no bundles: it was built without a signing key, or its player has no `bundles` module (a `lite2d` or `lite3d` player; their `-bundles` twins have it). Also a remembered key the game cannot keep, and `Bundles.enable` in the editor's Play. | Build the game with a signing key (it then gets a player with the module); follow the message. |

`Bundles.compare` returns one row per bundle of the catalog: `name`, `file` (to download beside
the catalog), `path` (where to download it), `version`, `downloadSize`, `unpackedSize`, `sha256`,
`data`, `installedStamp` (0: none in use), `installedStatus` (the status of the device's build of
that name; absent when it has none), `catalogStamp`, `ownKey` (it needs `Bundles.unlock`),
`status`, and with `incompatible` and `installed_unusable`, `code` and `reason`:

| Row status | Meaning |
|---|---|
| `not_installed` | No bundle of that name is in the build or on the device. |
| `update_available` | The catalog's build is newer than the one in use. |
| `up_to_date` | That build is in use, mounted and waiting for a restart, or on the device waiting for its key (`installedStatus` is `locked`: unlock it, do not download it). |
| `installed_newer` | The device has a newer build than the catalog (an old catalog, replayed, is harmless). |
| `disabled` | That build is on the device and startup protection disabled it. |
| `incompatible` | This player cannot mount that build: `code` is `needs_app_update` or `wrong_platform`. |
| `installed_unusable` | That build is on the device and refused there: `code` is its status (`needs_update`, `corrupt`, `bad_signature`, ...). Downloading it again changes nothing. |

`Bundles.compare` reads no network and no file but the catalog and the bundle state. It refuses a
catalog whose signature fails (`bad_signature`), one of another platform or backend
(`wrong_platform`), and one of a newer catalog format (`needs_app_update`). It never offers a build
the device already has.

## What happens at start

At every start the player gathers the bundles built into the game and the `*.jbundle` files of
`data://bundles/`, and checks each file's signature against the keys of the build (nothing is
trusted from an earlier run). A file is a candidate when its signature verifies, it fits this
player (platform, graphics backend, texture formats, content format, player modules, C++ script
classes) and startup protection has not disabled it.

- **For each bundle name, the highest build stamp is active**; the other builds of that name are
  superseded and not read. A file of `base` with a newer stamp than the build replaces the
  build's menu; an older one is ignored.
- **Newest wins, per file.** A file held by several active bundles is read from the bundle with
  the highest stamp (a tie goes to the name that sorts first). Scenes, prefabs and String Table
  namespaces held by several bundles come from the newest the same way.
- **Order never matters.** The result is the same whatever order files were downloaded or
  mounted in.
- **A newer build replaces the older one whole.** A file only the older build of a name holds is
  not read, also when that older build is the one inside the game: no read, existence check or
  listing sees it. A file you deleted from `base` before exporting it again is gone from games that
  took the newer `base`.
- **Settings.** The project settings applied at start are those of the active bundle with the
  highest stamp, so a minigame that needs a new layer or collision pair works on an old install
  after a restart. The window, the app's identity and storage folder, logging and crash reporting
  are read before the bundles mount and always come from the build. The start scene comes from
  the active `base`.
- **Every read is checked.** Each file of a downloaded bundle is checked against the hash its
  signed index records every time it is read, so a file changed on the device after the download
  is caught too (`corrupt`). Files built into the game are trusted as the app's own package is.

The log names what it found: `Bundles: 1 embedded, 2 files in <folder>; active: base 1000
(embedded), minigame-n 2000 (file)`, then a line for each file that is not used and why. A
Development Build started with `--allow-unsigned-bundles` also mounts unsigned files; a release
player never does. `--scene <name>` may name a scene of the build or of an active bundle file.

## Updating content

Export the bundle again and upload the new file and the catalog: a newer stamp wins at the next
start, on every device that downloads it. Updating the menu, a shared script or the project
settings is exporting `base` again. There is no separate kind of update bundle. A bundle
downloads whole, and `base` holds everything no download-only bundle holds: every scene left in
it and, under Ship All Assets, every file nothing reaches (measured: an arcade of 13 minigames
with one of them in a bundle, a menu text fix was a 327 MB `base`). Move what is not the menu into
bundles before you rely on `base` updates.

A file mounted while the game runs (`Bundles.mount`) makes a new bundle name active at once: its
scenes load and the files only it holds become readable. What happens to content the game already
has, when the file holds newer copies of it or is a newer build of an active bundle, is
**Project Settings > Player > Bundles > Apply Updates** (`Bundles.mount(path, {apply = ...})`
overrides it for one call):

- **At Next Start** (the default). Nothing already in use changes: newer copies of files, a newer
  build of an active bundle (`pending_restart`) and newer settings wait for the next start. The new
  bundle's Lua is checked against the modules as they run now, so a bundle that needs a newer copy
  of a shared module gets its own copy, or `restart_required` when that module is single-copy.
- **When Mounted.** The game is brought to the content a start would choose, at a safe point:
  between two frames, with no scene being built, loaded or preloaded and no asset load in flight.
  The mount waits for one up to 20 seconds after the file was verified; when none comes it mounts
  At Next Start instead and answers `restart_required`, naming what was loading. At the safe point:
  - every Lua module and attached script whose copy changed is hot reloaded: instances keep their
    identity and field values, modules keep their tables (`reloaded`); one that fails to reload
    keeps its old code (`failedToReload`, with `path:line: message`). A module that keeps state
    must survive a reload as it does in the editor's Play (`onReload`: docs/mcp/guide/lua-api.md,
    section 7);
  - a file not loaded yet is read from its new copy when it loads (`replaced` lists them). An asset
    in use keeps its old copy until nothing uses it, in practice the next scene load: every pool
    entry nothing uses is dropped, so the next load reads the new copy. A loaded scene is not
    rebuilt; loading it again gives the new one;
  - the settings that can change in a running game apply at once: tags, layers, sorting layers and
    the transparency sort, the 2D and 3D collision matrices and trigger queries, shader globals,
    the input actions and dead zone, the String Tables and default language, the audio mixer. The
    ones fixed at start (window, canvas, threading, physics capacities, the audio device and voices,
    HTML UI, textures, logging, crash reporting, navigation...) wait for the next start and are
    named in `settingsWaitingForRestart`;
  - a running bundle the new content refuses (for example a newer `base` whose single-copy module
    it breaks) is either stopped (`stopped`): its files are no longer read and its scenes no longer
    load, while a scene of it running now keeps running on what it loaded and its prefabs stay
    registered; or kept as it was until the next start (`kept`). Each entry gives the reason and
    the fix, and a Lua copy a stopped bundle still runs is not reloaded.

  `Bundles.unlock(name, key, {apply = "when_mounted"}, callback)` works the same way: the unlocked
  bundle's own new files are readable when the call returns, and the rest is applied at the next
  safe point (`result.applies` is `"next_frame"`), whose result the callback gets.

## Compatibility between bundles

On Android, export the player and its downloads with the same **Android ETC2 Fallback** setting.
When the player uses the `android_etc2` texture index, a bundle with only `mobile` textures
gets `wrong_platform`. At startup the fallback index can be selected before the graphics
driver reports ASTC support. Bundles without cooked textures work with either index.
New catalogs list the texture families so `Bundles.compare` can report a mismatch before
download. With an older catalog, check `Bundles.info(path).compatible` after downloading.
Both mount modes check the file itself.

Files need no rule: a bundle always holds its own copy of every file it uses, so nothing it needs
goes missing, and the newest copy is the one read. Lua modules shared between bundles need one:
a menu exported in June may have changed a module that a minigame exported in March still calls.

At export, the editor reads every Lua file of the bundle and records in it what the file **uses**
from each module it requires (`M.name`, `M:name(...)`, `M["name"]` on a local bound to
`require("...")`, and `require("...").name`) and what it **exports** (`function M.name`,
`M.name = ...`, the fields of the returned table). On the device, each bundle is checked against
the newest copy of every module it requires. A bundle is **broken** against that copy when a name
it uses is not exported there, or when the two copies have different `---@compat` numbers. A
broken bundle runs **its own copy** of the module: a second instance, loaded from its own file,
whose own `require`s resolve the same way. `Bundles.list()` names such modules in
`privateModules`. The check works both ways: a new bundle is also protected from an older module
that lacks what it uses.

An attached script (a Script component in a bundle's scene) is checked the same way: by its
`---@compat`, and by the properties the bundle's scenes set on it, which the newest copy must still
declare with the same type. A broken scene instantiates the bundle's own copy of the script.

### `---@single_copy`

A module that keeps state for the whole game must never run twice: two instances would each hold
half the truth. Mark it with a line `---@single_copy`:

```lua
-- shared/Wallet.lua: the player's coins, for the menu and every minigame
---@single_copy
local Wallet = { coins = 0 }
function Wallet.add(n) Wallet.coins = Wallet.coins + n end
function Wallet.spend(n) ... end
return Wallet
```

When a single-copy module (marked in either copy) breaks a bundle, the bundle is not mounted: its
scenes do not register and it reports `needs_update`, naming the module and the missing names,
until a newer build of it is installed (`restart_required` when it was mounted while the game
runs). Typical single-copy modules: currencies and wallets, inventory, the audio manager, ads,
in-app purchases, analytics, save data. A module of helper functions without state (math, string
formatting) does not need it: a bundle that runs its own copy of it is fine.

**`base` is never refused because of another bundle.** When `base` would be broken against the
newest copy of a single-copy module that another bundle supplies, that bundle is refused instead
(`needs_update`, naming `base`, the module and what is missing), so the game always has its menu.
A newer build of `base` itself that changes a single-copy module refuses the older bundles that
need the old one.

### `---@compat`

A line `---@compat <n>` (a whole number; 0 without one) marks a change the analysis cannot see.
Raise it when a function keeps its name but changes what it does (`Wallet.price` now returns cents,
not coins), or when an attached script renames a callback: every bundle exported with the old
number is then broken against the new copy and runs its own (or is refused, for a single-copy
module).

### What is not detected

The check reads names, not behaviour. It does not see:

- methods called on objects (`local w = Wallet.new(); w:spend(3)`);
- names built in code (`M["get" .. kind]`);
- a callback of an attached script that was renamed;
- a function that kept its name and changed its behaviour.

The last two are what `---@compat` is for. A module whose returned value the analysis cannot follow
(it returns a function, a call's result or a table with a metatable, or stores its table elsewhere)
has open exports: no name can be missing from it, so only `---@compat` breaks bundles against it.
The export report repeats this list.

It sees too much in one case: a field that other files assign and read (`App.scene = self.scene` in
one script, `App.scene` in another) is a name the module never exports, so it is missing from every
copy, and the first copy of the module that changes breaks every bundle that reads it (and refuses
them, for a single-copy module). Declare such fields in the module's own table:
`local App = { inBackground = false, scene = false }`.

Before you upload, `bundle check` with the new files and the
ones players have prints every break it finds.

Inside the game, `package.loaded[name]` is the instance the calling script's bundle sees, and
`pairs(package.loaded)` lists only the modules no bundle holds.

## Startup protection

A new bundle file is **on probation** until the game has started with it: the start scene has
loaded and ten seconds have run without a script error, or the game called
`Bundles.markHealthy()`. A start with a bundle on probation **fails** when the session ends
uncleanly before that (a crash, a kill) or a Lua error is raised in that window. A quit or a
suspend the platform reports does not count, and the ten seconds do not run while the app is in the
background.

After **two failed starts** the bundle file is **disabled**: the build before it runs again (an
older file of that name, else the build's own), and `Bundles.list()` shows it `disabled`. A failed
start counts against every bundle on probation in it. `Bundles.enable(name)` puts a disabled
bundle back on probation with its count at zero, from the next start, so a game can retry them one
at a time. Once a newer build has passed probation, the older files of its name are deleted.

A bundle mounted while the game runs is not on probation in that session: its probation is the
next start. Bundles built into the game are never on probation. Call `Bundles.markHealthy()` when
the game knows it started well (the menu is up and responds), so a slow first scene does not keep
the window open.

## Removing bundles

After an app update, the same ten-second window or `Bundles.markHealthy()` releases verified
downloads superseded by an active built-in copy of the same name and equal or higher stamp.
A script error during the window leaves them in place. If no download was on probation,
`markHealthy()` still returns false. Newer downloads and files needed as fallbacks for a
download on probation stay on disk.

`Bundles.remove(name)` deletes the files of that name that are in `Bundles.directory` when it is
called. A mounted bundle stays in use until the game ends: its file is deleted at once (its reads
go on), on Windows when the game ends. A deletion left for later deletes only that build: a newer
file downloaded to another path meanwhile is kept. A bundle built into the game cannot be removed.
Nothing can be unmounted while the game runs.

## Engine compatibility

A bundle records what it needs, and a player refuses one it cannot run (`needs_app_update` or
`wrong_platform`, with the reason) before mounting it:

- **The content format.** Every build of this editor writes content format 1.15 (prefabs are known
  by their GUID: their files are `prefabs/<guid>.jpfb`, and Lua's prefab ids are handles of the
  running game). A bundle of a newer major needs an app update; one of an older major needs a new
  export. Keep exporting bundles with the editor version that built the game players have; a newer
  editor's content may use what the installed player skips.
- **The player modules.** A build picks the smallest player that holds what `base` and the
  Include In Build bundles reach (Strip Engine Code); download-only bundles are not counted. A
  bundle that needs a module the shipped player left out (the HTML UI, video, 3D or 2D physics)
  cannot mount (`needs_app_update`). A game that will get bundles using other modules than its
  first release turns **Strip Engine Code** off, or reaches those modules from `base`. The
  `bundles` module itself is always there in a game with a signing key ([What a game build
  ships](#what-a-game-build-ships)).
- **C++ script classes.** A bundle holds no native code. Its scenes may only use C++ scripts the
  installed game was compiled with (`W-BUNDLE-CPP-SCRIPT` at export).
- **The platform, graphics backend and texture formats** of the export.

Gate bundles by app version on your server: serve each app version the catalog of bundles exported
for it. `Bundles.info(path)` and the catalog's rows say whether this player can mount a bundle
before it is downloaded.

## Platform notes

Where `data://bundles/` is ([saved-data.md](saved-data.md), Platforms and folders, has the whole
table):

| Build | `data://bundles/` |
|---|---|
| Desktop, prebuilt player | `bundles/` in the working directory the player is started in (Explorer, `run_build` and Build And Run start it in the build's folder) |
| Desktop, Compile build | `bundles/` in the per-user folder named after the Application Identifier (`%APPDATA%\<id>`, `~/.local/share/<id>`, `~/Library/Application Support/<id>`) |
| Android | the app's internal files, `files/bundles/` |
| iOS | `Documents/bundles/` |
| Web | `/datafs/bundles/` in IndexedDB |

The start's log line names the folder.

- **Backups**: a game that ships bundles keeps that folder out of the device's backups. iOS and
  macOS mark it excluded from backup when the game starts (content the app can download again is
  not to be backed up); the Android manifest names backup rules that leave out `files/bundles/`.
  Saves stay in the backups.
- **Android**: bundles built into the game are read from the APK (or the App Bundle's
  `game_content` pack); uninstalling the app or clearing its data deletes the downloaded ones.
  Store delivery (Play Asset Delivery's on-demand and fast-follow packs) is not used; the
  install-time `game_content` pack is unchanged.
- **Web**: IndexedDB is restored into the page's memory at start, so every downloaded bundle is
  held in memory for as long as the page runs, on top of what the game loads: measured, a 4.2 MB
  bundle took about 15 MB of the page's heap and 4.2 MB of IndexedDB. A web game has at most 2 GB
  of memory and mobile browsers stop pages well before that: keep what a web game downloads
  small, and its total well under the memory the game itself needs. The browser's storage quota
  limits it too. **Two games served from one site share `/datafs/bundles/`**: their bundle files
  and bundle state are in one folder, so give each game its own site (origin).
- **Stores**: both stores allow downloading interpreted code that does not change what the app
  is; you answer for your own use.

## Limits

- No native code in a bundle: no C++ scripts, native plugins or engine. A bundle is scenes,
  prefabs, assets and Lua.
- No unmounting while the game runs; removal takes effect at the next start.
- On the web, every downloaded bundle is held in memory, and games of one site share the bundles
  folder.
- A bundle downloads whole: no download of only the files that changed, and files two bundles
  share are stored twice on the device.
- Store delivery systems (Play Asset Delivery on demand, iOS On-Demand Resources) are not used.

## Testing in the editor

In editor Play the game runs from the project, not from a build: every bundle's content is the
project's. To try a download flow, select a bundle in Build Settings > Bundles and turn on
**Simulate Not Installed** (agents: `edit_bundle {action: set, name, simulate_not_installed: true}`).
It is yours alone, kept in `.jasperengine/user/bundles.yaml`, never in the project. In Play that
bundle is then not installed: `Bundles.list()` leaves it out, its scenes do not load, and the files
only it holds do not open ("<path> is in bundle 'x', which is not installed"), until the game mounts
a `.jbundle` file of its name from the Play data folder's `bundles/` (`data://` in Play:
`.jasperengine/user/rundata`). Stop ends it: the next Play starts with the bundle not installed again.

What `Bundles` answers in Play:

- `list()`, `get(name)`: `base` and every bundle, `active`, source `"embedded"`, stamp the Play's
  start, the project's version, Data and scenes; a mounted file's bundle shows source `"file"` with
  the file's path and stamp.
- `mount(path, options, callback)`: the file is checked for real, off the main thread (its envelope,
  its signature against the project's public keys, its manifest; with Key Own the key the game
  gives). A file of a bundle marked not installed installs it: its scenes register and its files
  open, from the project. A file of an installed bundle changes nothing; one of a bundle the project
  does not define is refused (`not_available`).
- `info(path)` checks a file as `mount` does; `compare(catalog)` checks a real catalog's signature
  and gives rows as a player would (an installed bundle in use at the Play's stamp, a marked one
  `not_installed`, one the project does not define `incompatible`).
- `unlock(name, key, ...)` opens the newest locked file of that name with the key and mounts it;
  `forget` does nothing; `remove(name)` deletes that name's files from `bundles/` (a mounted one
  stays until Stop); `enable` answers `not_available` and `markHealthy()` returns false.

Play does not show everything a player would: it does not check a file's platform, shader
language, texture families, content format, modules or C++ classes; both Apply Updates modes
behave alike (the content is the project's either way); `remember` keeps no key; there is no
startup protection; an encrypted catalog answers `locked` and a file encrypted with the project's
content key is taken on its signature (Play has no content key); the catalog's platform is not
checked. Files in `bundles/` stay between Play sessions as the rest of Play's `data://` does, and
are mounted only when the game mounts them.

**The Play trace.** While the project defines a bundle, Play records every content file the game
opens, against the bundle of the scene loaded at the time. After Stop, the files a bundle's scenes
opened that the bundle does not hold (a path the analysis could not see) go to the Console, one
warning per bundle, and to that bundle's Warnings in Build Settings, each with **Add To Extra
Paths** (the file, or its folder's `dir/*` when more files of that folder are missing; for `base`,
Always Include is the place). Agents read them as `get_build_info`'s `play_trace_missing`. The
trace is kept in `.jasperengine/bundle-play-trace.json` across Play sessions, at most 100 files per
bundle, and an entry goes once the bundle holds the file. It costs nothing outside Play and never
ships.

On a real build: build the game, export the bundles with a later stamp, and put the files in the
game's bundles folder (agents: `run_build {bundles}`, which puts them where that player reads
`data://bundles/` and returns `bundles_folder`), or serve them locally and let the game download
them.

## Troubleshooting

| Code | Cause | Fix |
|---|---|---|
| `E-BUNDLE-NAME` | A bundle named `base`, two bundles of one name, or a name with other characters than lowercase letters, digits, `-` and `_`. | Rename it. |
| `E-BUNDLE-DEFINITION` | The bundle's definition is invalid (no scene, an invalid Extra Paths glob, an empty or repeated Data key, Key Own on `base`, an unreadable file). | The message names the field. |
| `E-BUNDLE-SCENE-NOT-IN-BUILD` | A bundle scene is not in Scenes In Build. | Add it to Scenes In Build, or remove it from the bundle. |
| `E-BUNDLE-SCENE-UNKNOWN` | A bundle names a scene the project no longer has. | Remove it from the bundle. |
| `E-BUNDLE-START-SCENE` | A bundle names the start or the loading scene. | Remove it: `base` holds them. |
| `E-BUNDLE-SCENE-TWICE` | A scene is in two bundles. | Keep it in one. |
| `E-BUNDLE-MISSING-ASSET` | A bundle's scene or prefab references an asset that is missing. | Point the reference at an asset or clear it (Window > Assets > Missing Assets). |
| `E-BUNDLE-EXCLUDED` | A file the bundle needs is excluded from the build (Exclude From Build, a Build Profile). | Remove the exclusion or the reference. |
| `E-BUNDLE-STRING-TABLE-MISSING` | A scene lists a String Table the project does not have. | Remove it from the scene's String Tables, or restore the file. |
| `W-BUNDLE-PATH-UNRESOLVED` | A script builds a path from values known only at run time. | Write a fixed folder into the path, or add the files to Extra Paths. |
| `W-BUNDLE-CPP-SCRIPT` | A bundle scene uses a C++ script. | Ship a player built with that class, or use a Lua script. |
| `W-BUNDLE-CATALOG-REPLACED` | The output folder's catalog was not one the project's keys verify, and was replaced. | Export every bundle of the platform into one folder. |
| `W-BUNDLE-EMBEDDED-MISSING` | A player build could not find some files of a bundle it ships. | Build again; report it if it stays. |
| `W-BUILD-OVER-BUDGET` | A bundle downloads more than the Download Budget. | Move scenes to another bundle, or raise the budget. |
| No signing key | Build Bundle is disabled; the export fails. | Build Settings > Bundles > Signing > Create Key, or set `JASPER_BUNDLE_SIGNING_KEY`. |
| Every `Bundles` call answers `not_available` in a built game | The game was built without a signing key, or with a player that lacks the `bundles` module. | Create the key, then build the game again: the build takes a player with the module (`lite2d-bundles` or `lite3d-bundles` instead of `lite2d` or `lite3d`). |
| `bad_signature` after a key rotation | The bundle is signed with a key the installed game was built before. | Sign with the older key (**Sign With**) until players have an app update that lists the new one. |

In a game, the log's `Bundles:` lines name every file that is not used and why, every failed start
counted, and every bundle disabled.

## Content protection

**Project Settings > Player > Build > Protect Content** encrypts what release builds and bundles
ship and turns their Lua into bytecode: [shipping.md, Content protection](shipping.md#content-protection).
It does not make taking the content impossible.

A bundle whose **Key** is **Own** is encrypted with a key of its own, with or without Protect
Content. The export writes that key beside the bundle as `<file>.jbundle.key` (64 hex digits, the
same for every export of one stamp) and never into a build: your server gives it to players
entitled to the bundle. On a device the bundle is `locked` until the game gives it the key with
`Bundles.unlock(name, key)` or `Bundles.mount(path, {key = key})`; a wrong key answers `bad_key`.
Without `remember` the key is never written to the device and the bundle is locked again at the
next start (your server can take access back). With `{remember = true}` the key is kept in the
bundle state file, sealed with the game's content key, and the bundle opens at later starts with
no network, until `Bundles.forget(name)`; this needs a build with Protect Content (elsewhere the
call answers `not_available`). A locked bundle takes no part in a start, and `Bundles.info` gives
only its name, stamp, platform and shader language. `base` cannot have its own key: the first start
has none. `bundle info <file> --key <file>.jbundle.key` opens such a bundle on your computer.

## How it is stored

For the curious; the detail is in docs/specs/content-bundles.md.

- **`EditorSettings/Bundles/<name>.bundle`**: YAML, `formatVersion: 1`, `scenes` (GUID and path),
  `extraPaths`, `includeInBuild`, `data`, `key`; keys a newer editor adds are kept.
- **`EditorSettings/BundleSigning.yaml`**: the public keys (`id`, `publicKey`, `created`) and which
  one signs, and the content keys by id (`contentKeys`) and which one is current.
- **The secret key file** (outside the project): JSON with the signing keys' seeds and the content
  keys, for every key Create Key and Create Content Key added.
- **`.jbundle`**: a pack of format version 2 (the `.jpak` magic). A 72-byte header, a clear
  envelope (build stamp, the id of the key that opens it, name, platform, shader language), each
  file's stored bytes (Zstandard or as they are, encrypted when protected), an index with each
  file's path, sizes, method and the SHA-256 of its stored bytes, and an 80-byte signature trailer
  over the header, the envelope and the index. The bundle's manifest is the entry `bundle.json`:
  name, stamp, version, platform, shader language, texture families, content format, player
  modules, C++ classes, scenes, prefabs by GUID, Data, the project settings, String Tables, and per
  Lua file its uses, exports, compat, single-copy mark and the SHA-256 of its source (copies of one
  source are one module, whatever the pack stores of them).
- **`.jcatalog`**: a 116-byte header (`JCAT`, version, flags, the signer's key id, the signature,
  a nonce) and the catalog's JSON, encrypted with Protect Content. The signature covers every byte
  of the file but itself.
- **In a build**: `bundles/index.json` (the build's stamp, the embedded bundles' names, every public
  key) and `bundles/<name>.json` (each embedded bundle's manifest).
- **On a device**: `data://bundles/*.jbundle` and `data://bundles/bundle-state.json` (probation,
  failed starts, disabled files and remembered keys), written so that a crash never leaves it
  half-written.
