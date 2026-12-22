# Swappy's SwappyDisplayManager in JasperEngine

- Upstream: AOSP `platform/frameworks/opt/gamesdk`, `main` at `044fd03c4a7d`,
  `games-frame-pacing/extras/src/main/java/com/google/androidgamesdk/SwappyDisplayManager.java`.
- Vendored: `SwappyDisplayManager.java` and `LICENSE` (Apache-2.0). No local changes.
- It is the class `androidx.games:games-frame-pacing:2.0.0` embeds as dex bytes in its native library: the same
  members and native methods. Recheck it against the embedded dex when that pin changes (`editor/export/AndroidNativeBuild.cpp`,
  `engine/workspaces/androidstudio/app/build.gradle`).
- Why the app's own dex carries it: the AAR has no Java classes, so Swappy loads this class from those bytes with
  an in-memory class loader that knows no app library folder. The constructor's `System.loadLibrary` of
  `android.app.lib_name` then fails and logs `E SwappyDisplayManager: ... couldn't find "libjasperengine-android.so"`
  on every launch (#971). Swappy tries the activity's class loader first, which finds this copy and the library.
- `engine/workspaces/androidstudio/app/proguard-rules.pro` keeps it: only native code names it.
