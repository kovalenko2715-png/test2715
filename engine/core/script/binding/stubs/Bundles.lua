---@meta _
-- Hand-written: Bundles is bound with the Lua C API (engine/core/script/binding/BundleClassesLua.cpp),
-- which the generator does not read. docs/specs/content-bundles.md R42.

---What a call that fails returns after nil (mount's callback gets it second)
---@class BundleError
---@field code string # active, superseded, pending_restart, disabled, locked, needs_update, needs_app_update, wrong_platform, bad_signature, bad_key, corrupt, restart_required, not_in_bundle_directory, not_available
---@field message string # what went wrong and the fix

---A bundle the game knows: built in, or a file of Bundles.directory
---@class BundleInfo
---@field name string
---@field stamp integer # the build stamp: the newer build of a name wins
---@field version string # the project's display version at the export
---@field source "embedded"|"file"
---@field path string # "data://bundles/<file>", "" when embedded
---@field status "active"|"superseded"|"pending_restart"|"disabled"|"locked"|"needs_update"|"needs_app_update"|"wrong_platform"|"bad_signature"|"bad_key"|"corrupt"
---@field data table<string, string> # the bundle's Data rows
---@field scenes string[] # scene names
---@field privateModules string[] # the Lua modules it runs its own copy of
---@field reason string # why it has this status, and the fix ("" for a plain active bundle)

---A bundle file read without mounting it
---@class BundleFileInfo
---@field name string
---@field stamp integer
---@field version string
---@field platform string
---@field shaderLanguage string
---@field data table<string, string>
---@field scenes string[]
---@field downloadSize integer # bytes of the file
---@field unpackedSize integer # bytes the game reads of it
---@field locked boolean # it has a key of its own, not given: only name, stamp, platform and shaderLanguage are known
---@field compatible boolean # this player can mount it
---@field reason string # why not

---Bundles.mount's options
---@class BundleMountOptions
---@field apply? "next_start"|"when_mounted" # default: Project Settings > Player > Bundles > Apply Updates
---@field key? string # the bundle's own key (64 hex digits) from the game's server
---@field remember? boolean # keep that key for later starts

---A Lua file a When Mounted mount hot reloaded, or tried to
---@class BundleReload
---@field path string # as require reads it: "shared/Economy.lua"
---@field instances integer # live script instances it reloaded (a module: 1 when it was loaded)
---@field warnings string[]
---@field error? string # failed: why it kept its old code

---A running bundle the table a When Mounted mount built refuses
---@class BundleStopped
---@field name string
---@field stamp integer
---@field reason string # why, and the fix
---@field runningScenes string[] # its scenes still running on what they loaded

---What a mount did
---@class BundleMountResult
---@field name string
---@field stamp integer
---@field status string # the bundle's status after the mount
---@field activated string[] # bundles that became active
---@field reloaded BundleReload[] # hot reloaded files (When Mounted)
---@field failedToReload BundleReload[] # files that kept their old code (When Mounted)
---@field waitingForRestart string[] # bundles used from the next start
---@field settingsWaitingForRestart string[] # When Mounted: settings fixed at start that changed ("physics3D", "window", ...)
---@field stopped BundleStopped[] # When Mounted: bundles the new table refuses, no longer active (their running scenes keep running)
---@field kept BundleStopped[] # When Mounted: bundles the new table would refuse, kept as they were until the next start
---@field scenes string[] # scenes it made loadable (SceneManager.loadScene)
---@field replaced string[] # When Mounted: files now served by a newer copy (pack keys)
---@field applies? "next_frame" # Bundles.unlock When Mounted: the rest is applied at the next safe point (its callback gets that result)

---One bundle of a catalog against what the device has
---@class BundleCompareRow
---@field name string
---@field file string # the file to download
---@field version string
---@field downloadSize integer
---@field unpackedSize integer
---@field sha256 string # of the file
---@field data table<string, string>
---@field installedStamp integer # 0: none in use
---@field catalogStamp integer
---@field ownKey boolean # it needs its own key (Bundles.unlock)
---@field status "not_installed"|"update_available"|"up_to_date"|"installed_newer"|"disabled"|"incompatible"|"installed_unusable" # installed_unusable: this build is on the device and refused there (code says why): do not download it again
---@field code? string # with incompatible: "needs_app_update"|"wrong_platform"; with installed_unusable: the device file's status (needs_update, corrupt, ...)
---@field reason? string
---@field installedStatus? string # the status of the device's build of that name; nil when it has none
---@field path string # where to download it: "data://bundles/<name>-<stamp>.jbundle", one file per build

---Content bundles: scenes and their content exported apart, mounted from Bundles.directory.
---A failing call returns nil and a BundleError. A player built without the bundles module answers
---every call with not_available (list, get and markHealthy return their empty value and the error).
---@class Bundles
---@field directory string # "data://bundles/": where bundle files go (Http.download there)
Bundles = {}

---Every bundle the game knows, by name, the newest build of a name first
---@return BundleInfo[]
---@return BundleError|nil
function Bundles.list() end

---The bundle of that name in use, else the newest the game knows; nil when none
---@param name string
---@return BundleInfo|nil
---@return BundleError|nil
function Bundles.get(name) end

---A bundle file of data:// read without mounting it
---@param path string
---@return BundleFileInfo|nil
---@return BundleError|nil
function Bundles.info(path) end

---Compares a catalog (its bytes, or a data:// path to the .jcatalog file) with what is installed: what to download.
---Download a row's file to row.path (never over the file in use), then Bundles.mount(row.path)
---@param catalog string
---@return BundleCompareRow[]|nil
---@return BundleError|nil
function Bundles.compare(catalog) end

---Verifies a file of Bundles.directory off the main thread and mounts it: a new bundle's scenes load at once.
---At Next Start, a newer build of an active one waits for the next start; When Mounted, the running game takes it
---between two frames once nothing loads (Lua hot reloaded, settings that can change applied), or the mount falls
---back to At Next Start with restart_required. callback(result, err) runs on the main thread
---@param path string
---@param options? BundleMountOptions
---@param callback? fun(result: BundleMountResult|nil, err: BundleError|nil)
function Bundles.mount(path, options, callback) end

---Gives a locked bundle its key (from the game's server) and mounts it: its own new files are readable when it
---returns. When Mounted (options.apply, else Project Settings > Player > Bundles > Apply Updates), the rest it brings
---(newer copies of files in use, Lua hot reloads, settings) is applied between two frames once nothing loads:
---result.applies is "next_frame" and callback(result, err) gets that result, as Bundles.mount's callback does (or
---restart_required when no such point comes). A wrong key gives bad_key at once
---@param name string
---@param key string # 64 hex digits
---@param options? {remember: boolean?, apply: ("next_start"|"when_mounted")?} # remember: keep the key for later starts
---@param callback? fun(result: BundleMountResult|nil, err: BundleError|nil)
---@return BundleMountResult|nil
---@return BundleError|nil
function Bundles.unlock(name, key, options, callback) end

---Drops a remembered key: the bundle is locked from the next start
---@param name string
---@return boolean|nil
---@return BundleError|nil
function Bundles.forget(name) end

---Deletes that name's files (a mounted one stays until the game ends)
---@param name string
---@return boolean|nil
---@return BundleError|nil
function Bundles.remove(name) end

---A bundle startup protection disabled goes back on probation (from the next start)
---@param name string
---@return boolean|nil
---@return BundleError|nil
function Bundles.enable(name) end

---This start is healthy: the bundles on probation leave it now; false when none was
---@return boolean
---@return BundleError|nil
function Bundles.markHealthy() end
