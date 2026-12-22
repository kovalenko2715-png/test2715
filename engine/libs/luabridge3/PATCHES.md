# LuaBridge3: local patches

`LuaBridge.h` is the amalgamated header of [LuaBridge3](https://github.com/kunitoki/LuaBridge3),
last updated from upstream master in `c338dffd8`. Every local change is listed here and marked in
the header by a `// JasperEngine (...)` comment. An upgrade takes the new upstream header and
applies each change again, in this order, then runs the tests named with it.

Lua is compiled as C (`engine/libs/lua/CMakeLists.txt`), so `lua_error` is a `longjmp`: it runs no
C++ destructor and ends no `catch` handler. Several changes exist for that reason.

## 1. S34 D6: failure paths out of line, registration cold (`2a032453b`)

`docs/specs/S34-player-size.md` D6, for the size of the player.

- `LUABRIDGE_COLD` and `LUABRIDGE_COLD_NOINLINE` (Config section).
- Registration (`Namespace`, `Class` and their `add*`, `begin*`, `end*` members) is cold, so it is
  optimised for size.
- The thunks' failures are raised from one function each: `raise_error_code`,
  `raise_argument_error`, and the exception helper (since S92: change 4). Each puts its message on
  the Lua stack before formatting, so no `std::string` is alive when the error leaves.
- `tostring_metamethod` is one function for every class (it never used its class parameter).
- Messages and behaviour unchanged.
- Test: `LuaBindingBench.CallsAndProperties` (`engine/tests/core/script/LuaBindingBenchTest.cpp`)
  compares builds; the binding tests under `engine/tests/core/script/`.

## 2. The exception helper calls `raise_lua_error` (`583652b17`)

S34's helper called itself (unbounded recursion: a stack overflow instead of a Lua error when a
binding threw). Fixed to format `e.what()`.

- Test: `Physics2DReview.LuaArgumentErrorsAreCatchableErrors` (editor tests),
  `tools/mcp/tests/test_shader_globals.py::test_library_parameter_bound_to_a_global`.

## 3. S92 R24, R25: overload dispatch without a pcall or a string per miss

`docs/specs/S92-htmlui-render-cost.md` R24, R25, D12. The JasperArcade port's patch, taken as is.

- Each overload entry gets a third field: a no-raise check of its arguments
  (`overload_arg_may_decode`), built from what `Stack<T>::get` accepts:
  - numbers and `const char*`: `Stack<T>::get` itself (it does not raise);
  - `std::string`: a string or a number;
  - a bound class (pointer, reference or value): `Userdata::isInstance` or nil;
  - anything else (`bool`, enums, `LuaRef`, containers, `std::optional`, `std::string_view`,
    the engine's own `Stack` specialisations): "can't tell", so the overload runs.
  - `lua_CFunction` overloads and `addConstructorFrom` have no check.
- `try_overload_functions` skips an overload whose check says no, without calling it.
- No error table and no string is made until every overload failed. Then a second pass builds the
  message stock builds: same order, same `#%d` numbering, the stored errors of the bodies that ran,
  and each skipped overload run again for its own error text.
- Test: `LuaOverloadDispatch.CallsMatchStockLuaBridge` (every result and message against
  `engine/tests/core/fixtures/luabridge/overload-dispatch.txt`, captured from the stock header),
  `LuaOverloadDispatch.LaterOverloadBuildsNoErrorString`, `LuaBindingBench.OverloadMisses`.

## 4. S92 R26: no C++ object left behind by a Lua error

`docs/specs/S92-htmlui-render-cost.md` R26. Every path below used to `longjmp` over live C++
objects (the decoded `std::string` of an argument, a half-built container, a caught exception):

- **Argument decoding** (`make_arguments_list`). A pack whose decoded values are all trivially
  destructible keeps the decoder that raises in place. Any other pack decodes through
  `decode_arguments` into `std::optional`s, inside an `ArgumentDecodeScope`, and a failure is raised
  by `raise_argument_decode_failure` after they are destroyed. Same evaluation order as before (the
  compiler's order of a call's arguments), so the argument named is the one stock names.
- **A bound class that does not match** (`Userdata::getClass`). Inside a decode scope,
  `badArgument` records `luaL_argerror`'s index and names instead of raising (also for an element
  inside a container); the decoder raises the same `luaL_argerror` afterwards. The scope belongs to
  the frame that opened it: a light userdata token, never reused, sits in that frame's first slot
  past its arguments. A call nested in a decode (a `__gc` run by an allocation) still raises in
  place, and a record left by a `longjmp` out of a decode (a memory error) never matches again. The
  arguments past the stack top are read one slot higher, so they still read as "none".
- **Property setters** decode their value the same way (`decode_property_value`; the error keeps
  the setter's own text).
- **Exceptions** (`push_exception_message`, `raise_pushed_error`). The handler only pushes
  `e.what()`; the error is raised after the handler ended. A `longjmp` out of a `catch` block left
  the exception object alive and the runtime's caught-exception stack holding it
  (`std::current_exception()` stayed set).
- **Constructors**: the decoded arguments and the container of `container_forwarder` live in a
  block of their own; every error is raised after it. `ec.message().c_str()` temporaries became
  `raise_error_code`.
- **`read_only_error`** formats with Lua instead of a `std::stringstream`.
- Messages unchanged.
- Test: `LuaOverloadDispatch.NoLeakOnMiss`, `.NoLeakWhenEveryOverloadFails`,
  `.NoLeakOnWrongCallWithoutOverloads`, `.NoLeakWhenABodyThrows`, and the message test of change 3.

## 5. S92 R27: debug guards of the overload checks

`docs/specs/S92-htmlui-render-cost.md` R27.

- Where `LUABRIDGE_ASSERT` is active (no `NDEBUG`, or `LUABRIDGE_FORCE_ASSERT_RELEASE`), a check
  that says no also decodes the arguments (without raising) and asserts that the decode fails.
- The second pass of `try_overload_functions` asserts that no overload it runs succeeds. In a
  release build such a call still runs rather than being dropped.
- Test: the `LuaOverloadDispatch` tests in a build without `NDEBUG`.

## 6. S92, S95 REQ-2: nil and class metatables are not objects

Two values were read as an object and crashed the process (found by S95 WP-1):

- **nil as the object of a member call** (`Vector3.length(nil)`, `nil + v`, `nil < v`, an
  accessor reached through `debug.getmetatable`). `Userdata::get` returns a null pointer for nil,
  as an argument's nil means; the member thunks dereferenced it. They now take their object
  through `Userdata::getSelf`, which raises for nil the bad-self error any other value raises
  (`bad argument #1 to 'length' (Vector3 expected, got nil)`): member functions, const ones,
  C-function members, property getters and setters. A function or functor bound as a member with
  a pointer as its first parameter (`invoke_proxy_member_function`, `invoke_proxy_member_functor`,
  used by `push_member_function` and the class property helpers) refuses a nil object the same
  way; a reference parameter refused it already. Free and static functions keep nil as a null
  pointer.
- **A class's metatable as an object** (`debug.getmetatable(v)`: a table whose own metatable is
  itself). `getClass` matched it and used its null userdata pointer. It now matches only a full
  userdata; `Userdata::isInstance` answers false for anything else. The error names the type
  ("got table"), with the same expected name as before.
- Messages of every other call unchanged; the 22 nil-self calls of the dispatch fixture changed
  from a call on a null object to the bad-self error (deliberate, in the same commit).
- Test: `LuaBridgeSelf.*` (`engine/tests/core/script/LuaBridgeSelfTest.cpp`; each test crashed the
  process on the header before this change), `LuaOverloadDispatch.CallsMatchStockLuaBridge`.


## 7. Non-finite floats cross (#54)

`is_floating_point_representable_by` range-tested every value, and NaN and the infinities fail a
range test: a `float` holding one could not be pushed ("The native floating point can't fit inside a
lua number") nor read back from Lua. They are values of every floating point type, so they pass now;
a finite value outside the target type (a `1e300` for a `float`) still fails.

- Deliberate change of the dispatch fixture (`engine/tests/core/fixtures/luabridge/overload-dispatch.txt`):
  its 30 calls given `inf` or `nan` now reach the `float` overload (or decode as a float) where stock
  raised, and in 16 `pickL(inf|nan, ...)` calls Clang's order (arguments decoded first to last) now
  fails at argument 3 instead of argument 1, as GCC's order did already (the `[clang]` lines).
- Test: `LuaBridgePatches.NonFiniteFloatsCrossBothWays` (`engine/tests/core/script/LuaBridgePatchesTest.cpp`),
  `LuaOverloadDispatch.CallsMatchStockLuaBridge`.

## 8. A member view holds its object (#419)

A class-typed member read through a reference (a data member through `property_getter`, a member
function returning `T&` through `invoke_member_function` / `invoke_const_member_function`) is pushed
as a view (a `UserdataPtr`) into the object, not a copy. Nothing kept the object alive: once it was
collected (`local p = hit.point; hit = nil`), the view read freed memory. `anchor_member_view` sets
the object (argument 1) as the view's user value, so the object lives as long as its views. Writes
through a view still reach the object. Lua 5.4 (`lua_setiuservalue`; a full userdata of
`lua_newuserdata` has one user value, unused by LuaBridge).

- Test: `LuaBridgePatches.MemberViewKeepsItsObjectAlive`.

## 9. A class may refuse the object of a member call (#417, #599)

The application declares `bool luabridgeRefuseSelf(lua_State*, const C*)` beside a class `C`. It is
found by argument-dependent lookup for `C` and every class derived from it; for any other class the
default overload in `detail` is chosen and `has_self_check_v` is false, so nothing is checked.
`Userdata::getSelf` (member functions, const ones, C-function members, property getters and setters)
and `check_proxy_self` (functions and functors bound as members, a pointer or a reference object)
call it with the object before any argument is decoded: when it pushes a message and returns true,
that message is raised as a Lua error (`raise_pushed_error`). The engine refuses a GameObject handle
whose scene was deleted or whose GameObject was destroyed (`engine/core/object/EntityHandle.h`).

- Test: `LuaBridgePatches.RefusedObjectRaisesBeforeTheCall`; the engine's use:
  `EntityHandle.*` (`engine/tests/core/object/EntityHandleTest.cpp`).

## 10. The exact class is confirmed from the object's metatable (#104)

`Userdata::getClass` checked every object argument (and `self` of every member call) by reading the
object's const marker, then the class table from the registry (a hash lookup in the registry table,
which holds every Lua reference of the game and grows with it), then walking the parents. Each class
and const table now holds its own registry key under `getIdentityKey()`, set where `Class` registers
the tables. `getClass` first reads that key from the object's metatable. When it is the class asked
for (or its const table where a const object is allowed), the object is returned at once. Anything
else takes the unchanged walk: a derived object, a const object where none is allowed, a class table
(not a full userdata), an unrelated object, with the same results and messages.

- `detail::identityCheckEnabled()` (on by default) turns the check off: the engine reads
  `JASPER_LUA_CLASS_IDENTITY=0` (a benchmark's comparison).
- Test: `LuaBridgePatches.ClassIdentityConfirmsOnlyTheExactClass`; the cost:
  `LuaBindingBench.SceneScriptUpdateCosts`, `LuaBindingBench.CallsAndProperties`.

## 11. A class may refuse an object as an argument (#417, a game project on nightly-20261208)

The application declares `const char* luabridgeRefuseArgument(const C*)` beside a class `C` (found by
argument-dependent lookup; `has_argument_check_v`): it returns the message of an object that may not
be an argument, else null. LuaBridge's own decodes check it once the argument decoded:
`unwrap_argument_or_error` and the in-place branch of `decode_property_value` raise at once with
`luaL_argerror` (nothing is alive there, as for a bad class); `decode_argument` records it
(`ArgumentDecodeFailure::refused`) and `raise_argument_decode_failure` raises it after the decoded
arguments are destroyed. `Userdata::decodedObject` reads the object without a second class walk.
An application's explicit `luabridge::get` is not checked: an engine read of a field may run outside a
protected call. Every other class keeps the default overload in `detail`: nothing is checked.
The engine refuses a GameObject handle a script kept past its scene's unload or deletion
(`engine/core/object/EntityHandle.h`), so such a handle never enters C++ by value to be copied
(a copy is stamped with the scene's current unload count).

- Test: `LuaBridgePatches.RefusedArgumentRaisesAtTheDecode`; the engine's use:
  `EntityHandle.AStaleHandleIsRefusedAsAnArgumentAndCannotBeLaundered`.
- Carry it over on every update of the header.

## 12. A pointer Lua keeps may carry a token that refuses a stale or deleted object (follow-up of #891, #417)

A Scene kept by a script (`self.scene` in a module, a closure's or coroutine's local) is a pointer
userdata: after its scene was unloaded it answered for the unloaded scene (the editor's Play keeps a
replaced Scene alive), and after a load deleted it (an exported game) every call read freed memory.
A class opts in by declaring `void luabridgePointerToken(const C*, luabridge::detail::PointerToken&)`
beside it, found by argument-dependent lookup (`detail::has_pointer_token_v`); every other class
keeps the default overload in `detail`, which compiles every check below away.

- `UserdataPtr::push` of a `C*` (and `const C*`) asks the hook for a token: its object's lifetime
  (`std::weak_ptr<const void>`), a stamp, and a static `PointerTokenKind` (how to read the current
  stamp, the messages). With a kind, the pointer is pushed as a `UserdataPtrToken` (the same single
  userdata, larger; `Userdata::pointerToken()` is a virtual returning it, null for every other
  userdata); without one (a base class opted in for the check alone), as before.
- `detail::pointer_token_state` reads the lifetime first (expired: Deleted, the object is never
  read), then compares the stamp (changed: Stale).
- `Userdata::getSelf` (`checkSelfToken`, before change 9's hook) and `check_proxy_self`
  (`checkSelfTokenAt1`) raise the kind's message for a stale or deleted object of a member call.
- `Userdata::get` (an argument): inside an argument decode the object is recorded as a bad argument
  ("<class> expected, got <the kind's text>", raised after the decode as change 4 does); outside one
  (an engine read of a field) it reads as no object, without raising.
- `check_decoded_argument` (change 11's in-place check: arguments that decode without a scope, a
  property's in-place value) raises the same "<class> expected, got <the kind's text>" at once through
  `Userdata::refuseStaleArgument`; without it a stale pointer reached such a call as null.
- `Userdata::pointerState(L, index)` answers without raising (the engine's `Scene.exists`, a raw
  C-function property getter, which takes no self check).
- Storing, comparing (two pushes stay two objects), a table key and `tostring` never decode the
  object, so they never raise.
- `assert_complete_class<T>()` in `UserdataPtr::push`, `Userdata::get` and `Userdata::getSelf`: a
  class must be complete where its pointer is pushed or read (no code): the hook is declared beside
  the class, and a source seeing the class incomplete would otherwise instantiate these templates
  without the check (two definitions of one template). A source that names a class only by a
  forward declaration in a binding includes its header.
- The engine opts in `Scene` (its lifetime and unload count) and `EntityRegistry` (the check alone,
  for the members a Scene inherits): `engine/core/registry/EntityRegistry.h`,
  `engine/core/script/binding/CoreClassesLua.cpp`.
- Tests: `LuaBridgePatches.PointerTokenRefusesAStaleOrDeletedObject`,
  `LuaBridgePatches.PointerTokenPushIsOneAllocation` (a class with a token and one without: one
  allocation per push each); the engine's use: `EntityHandle.ASceneKeptByAScriptIsStaleOnceUnloaded`,
  `EntityHandle.ASceneKeptByAScriptAfterItsDeletionIsRefusedWithoutReadingIt`,
  `ScriptLifecycleTest.SceneObjectsKeptAcrossASceneLoadGoStale`; the cost:
  `LuaBindingBench.CallsAndProperties`.
- Carry it over on every update of the header.

## 13. A class may bring its object up to date before it is read (#1082)

A GameObject handle Lua kept (a table, a closure, another script) names its GameObject by scene and
id; after `SceneManager.moveGameObjectToScene` or `DontDestroyOnLoad` the GameObject is in another
scene, often with another id. The member call's object is brought up to date in change 9's hook,
but a by-value argument is copied inside `Stack<T>::get`, before change 11's check sees it, and an
application's explicit `luabridge::get` takes no check at all.

The application declares `void luabridgeFollowObject(C*)` beside a class `C`, found by
argument-dependent lookup for `C` and every class derived from it (`has_object_follow_v`); every
other class keeps the default overload in `detail`: nothing is called. `Userdata::get` (an argument
of any kind, a property's value, `check_proxy_self`'s object, an application's explicit get) calls
it with the object once its class is confirmed (and after change 12's token), before the pointer is
returned, so before any copy. The engine's hook is inline and is one branch on a flag while no
GameObject has moved (`engine/core/object/EntityHandle.h`).

- Test: `LuaBridgePatches.FollowedObjectIsUpToDateBeforeTheRead`; the engine's use:
  `PersistenceTest.WrappersMadeBeforeAMoveFollowTheObjects`,
  `PersistenceTest.WrappersFollowAPersistentObjectAfterTheLevelIsGone`; the cost:
  `LuaBindingBench.CallsAndProperties`.
- Carry it over on every update of the header.
