package com.jaspergameengine.jasperengine;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.Application;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.os.Build.VERSION;
import android.os.Build.VERSION_CODES;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.WindowManager.LayoutParams;
import androidx.activity.OnBackPressedCallback;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import com.google.androidgamesdk.GameActivity;
import com.jaspergameengine.bridge.JasperNative;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Set;

public class MainActivity extends GameActivity {

	// Load our native library:
	static {
		System.loadLibrary("jasperengine-android");
	}

	private UserSettings userSettings;
	private ClipboardManager clipboard;

	// One engine run in the process (AndroidMain.cpp, EngineRunGuard). Each instance's GameActivity
	// starts a native thread and its own native side (GameActivity.cpp's NativeCode, which shares the
	// process's one GameTextInput), and a second instance is created while the first lives: a relaunch
	// with CLEAR_TASK (the first is finishing), or an intent that stacks one (a deep link, the launcher
	// icon after a start that was not the launcher's, another app's start: the first is not finishing).
	// The second one decides in onCreate, before GameActivity makes anything:
	// - the first one is not going: the second YIELDS. It makes no native side (nativeFree), hands its
	//   intent to the running game's plugins, brings the first one's task to the front and finishes in
	//   onCreate: the running game goes on with its state.
	// - the first one is finishing: the second WAITS, with no native side either, and recreates itself
	//   once the first one's run has ended (its onDestroy has returned); its replacement starts the run.
	// Without the overrides below (a games-activity whose native entries differ: nativeFree() is false),
	// a waiting instance keeps a native side that starts no engine (AndroidMain.cpp's pump) and the
	// first one is finished. Main thread only.
	private static final ArrayList<MainActivity> live = new ArrayList<>();
	// the instance whose native thread may run the engine; null once its run has ended
	private static MainActivity engineOwner;
	// decided in onCreate before GameActivity starts the native thread, which reads it
	// (isEngineDeferred) before it starts anything
	private volatile boolean engineDeferred;
	// this instance has no native side: GameActivity's native entries below do nothing for it
	private boolean noNativeSide;
	// it yields to the running instance (finishes in onCreate)
	private boolean yielding;

	// The GameActivity native entries a native-free instance must keep from native code, all overridden
	// below. Checked once a process against GameActivity's declared native methods
	// (androidx.games:games-activity, version set in app/build.gradle): a new or changed one turns the
	// native-free path off (logged), so a fake native handle never reaches native code.
	private static Boolean nativeFreeChecked;

	static boolean nativeFree() {
		if (nativeFreeChecked == null) {
			boolean complete = true;
			for (Method method : GameActivity.class.getDeclaredMethods()) {
				if (!Modifier.isNative(method.getModifiers())) continue;
				Method own = null;
				try {
					own = MainActivity.class.getDeclaredMethod(method.getName(), method.getParameterTypes());
				} catch (NoSuchMethodException e) {
					// reported below
				}
				if (own == null || Modifier.isNative(own.getModifiers())) {
					Log.e("JasperEngine", "MainActivity does not override GameActivity's native " + method + ": a second instance keeps a native side (it waits, the running one is finished)");
					complete = false;
				}
			}
			nativeFreeChecked = complete;
		}
		return nativeFreeChecked;
	}

	// AndroidMain.cpp, on this instance's native thread
	public boolean isEngineDeferred() {
		return engineDeferred;
	}

	private native void onBackPressedNative();
	private static native boolean routeFieldKeyNative(View.OnKeyListener field, View view, int keyCode, KeyEvent event,
			int action, int repeatCount);
	private static native void imeVisibilityNative(boolean visible);
	// _exit(0) (AndroidMain.cpp)
	private static native void endProcessNative();

	// The app's activities that are not MainActivity (an SDK's ad or purchase screen), alive in the
	// process: the process stays while one is, or Android would make it again in a new one. Counted
	// from the first MainActivity on, main thread only
	private static final Set<Activity> otherActivities = Collections.newSetFromMap(new IdentityHashMap<Activity, Boolean>());
	private static boolean otherActivitiesCounted;

	private static void countOtherActivities(Application application) {
		if (otherActivitiesCounted) return;
		otherActivitiesCounted = true;
		application.registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
			@Override public void onActivityCreated(Activity activity, Bundle state) {
				if (!(activity instanceof MainActivity)) otherActivities.add(activity);
			}
			@Override public void onActivityDestroyed(Activity activity) { otherActivities.remove(activity); }
			@Override public void onActivityStarted(Activity activity) {}
			@Override public void onActivityResumed(Activity activity) {}
			@Override public void onActivityPaused(Activity activity) {}
			@Override public void onActivityStopped(Activity activity) {}
			@Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
		});
	}

	// Player > Android > End Process On Quit (android.endProcessOnQuit, default on): a game that quit
	// (Engine.quit: its activity finishes) ends its process once its engine run has ended, so every
	// later launch starts in a new process. In a cached process the next launch would run the game's
	// init again over what the first run left in its globals and statics. Null: the process ends;
	// else why it stays. Main thread only
	static String processStays(MainActivity ending, boolean ranEngine, boolean endProcessOnQuit) {
		if (!endProcessOnQuit) return "End Process On Quit is off";
		if (!ranEngine) return "this instance did not run the engine";
		if (ending.isChangingConfigurations()) return "a configuration change makes it again";
		if (!ending.isFinishing()) return "it is not finishing (the system may make it again with its saved state)";
		if (!live.isEmpty()) return "another MainActivity is alive or waiting";
		if (!otherActivities.isEmpty()) return "another activity of the app is alive (" + otherActivities.iterator().next().getClass().getName() + ")";
		return null;
	}

	// GameTextInput's InputConnection listens to the game view's keys from the view's creation and,
	// once the first text field gave the view focus, takes every key up, Back's too. Its listener
	// gets keys only while a field has the keyboard, and never Back (AndroidTextInput.h FieldKeyRoute)
	private class FieldKeySurfaceView extends InputEnabledSurfaceView {
		FieldKeySurfaceView() {
			super(MainActivity.this);
		}

		// (called by the InputConnection the super constructor makes)
		@Override
		public void setOnKeyListener(final View.OnKeyListener field) {
			super.setOnKeyListener(field == null ? null : new View.OnKeyListener() {
				@Override
				public boolean onKey(View view, int keyCode, KeyEvent event) {
					// a deferred instance's text input is the other instance's (GameTextInput is one per
					// process) and may be freed by its destroy: never touched
					if (engineDeferred) return false;
					return routeFieldKeyNative(field, view, keyCode, event, event.getAction(), event.getRepeatCount());
				}
			});
		}
	}

	@Override
	protected InputEnabledSurfaceView createSurfaceView() {
		return new FieldKeySurfaceView();
	}

	// the system hides the keyboard on its own too (Back, the keyboard's hide key)
	@Override
	public void onSoftwareKeyboardVisibilityChanged(boolean visible) {
		super.onSoftwareKeyboardVisibilityChanged(visible);
		if (!engineDeferred) imeVisibilityNative(visible);
	}

	// A prebuilt player's Project Settings (docs/specs/S30-shipping.md R13): <meta-data> of the
	// activity its package writes, since its code is not generated per game. A Compile build has
	// none and keeps the defaults (its source is patched instead).
	private boolean metaFlag(String name, boolean fallback) {
		try {
			android.content.pm.ActivityInfo info = getPackageManager().getActivityInfo(getComponentName(),
					android.content.pm.PackageManager.GET_META_DATA);
			if (info.metaData != null && info.metaData.containsKey(name)) return info.metaData.getBoolean(name, fallback);
		} catch (android.content.pm.PackageManager.NameNotFoundException e) {
			Log.w("JasperEngine", "no activity info: " + e);
		}
		return fallback;
	}

	private void hideSystemUI() {
		if (!metaFlag("jasperengine.fullscreen", true)) {
			// a windowed player fits inside the system bars
			WindowCompat.setDecorFitsSystemWindows(getWindow(), true);
			return;
		}
		// This will put the game behind any cutouts and waterfalls on devices which have
		// them, so the corresponding insets will be non-zero.
		if (VERSION.SDK_INT >= VERSION_CODES.P) {
			getWindow().getAttributes().layoutInDisplayCutoutMode
					= LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
		}
		// From API 30 onwards, this is the recommended way to hide the system UI, rather than
		// using View.setSystemUiVisibility.
		View decorView = getWindow().getDecorView();
		WindowInsetsControllerCompat controller = new WindowInsetsControllerCompat(getWindow(),
				decorView);
		controller.hide(WindowInsetsCompat.Type.systemBars());
		controller.hide(WindowInsetsCompat.Type.displayCutout());
		controller.setSystemBarsBehavior(
				WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
	}

	@Override
	protected void onCreate(Bundle savedInstanceState) {
		countOtherActivities(getApplication());
		// before super.onCreate: GameActivity starts this instance's native thread there
		final MainActivity owner = engineOwner;
		final String id = Integer.toHexString(System.identityHashCode(this));
		if (owner == null) {
			engineOwner = this;
			Log.i("JasperEngine", "MainActivity " + id + " created: it runs the engine");
		} else if (!owner.isFinishing() && !owner.isDestroyed() && nativeFree()) {
			yielding = true;
			noNativeSide = true;
			Log.i("JasperEngine", "MainActivity " + id + " created while " + Integer.toHexString(System.identityHashCode(owner))
					+ " runs the game: it yields to it (no native side) and finishes");
		} else {
			engineDeferred = true;
			noNativeSide = nativeFree();
			Log.i("JasperEngine", "MainActivity " + id + " created while the engine runs in another, which is going: it starts once that one is destroyed"
					+ (noNativeSide ? " (no native side until then)" : " (its native side starts no engine)"));
			// without the native-free path an instance stacked on a running one (not finishing) cannot
			// yield: the running one goes, so its run ends; older waiting ones go too (this one is newest)
			for (MainActivity other : live) {
				if (!other.isFinishing() && (other.engineDeferred || !noNativeSide)) other.finish();
			}
		}
		if (yielding) {
			super.onCreate(savedInstanceState);
			yieldTo(owner);
			return;
		}
		live.add(this);
		if (metaFlag("jasperengine.keepScreenOn", false)) getWindow().addFlags(LayoutParams.FLAG_KEEP_SCREEN_ON);
		// When true, the app will fit inside any system UI windows.
		// When false, we render behind any system UI windows.
		WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
		hideSystemUI();

		userSettings = new UserSettings(this);
		clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);

		// Games get Back as Escape. A callback, since Android 16 no longer sends it as a key.
		// A native plugin's listener may consume it first (an ad closing itself).
		getOnBackPressedDispatcher().addCallback(this, new OnBackPressedCallback(true) {
			@Override
			public void handleOnBackPressed() {
				if (engineDeferred) return;
				if (!JasperNative.dispatchBackPressed()) onBackPressedNative();
			}
		});

		super.onCreate(savedInstanceState);
		// a deferred instance serves no engine: no listeners, no native plugins (they get its replacement)
		if (engineDeferred) return;

		// display rotation and device orientation listeners (Screen.orientation, Input.deviceOrientation)
		JasperPlatform.onCreate(this);

		// native plugins: their onJasperInit, then the lifecycle listeners (JasperNative)
		JasperNative.dispatchInit(this, savedInstanceState);
	}

	// The lifecycle reaches native plugins' listeners after the activity's own handling

	@Override
	protected void onStart() {
		super.onStart();
		if (!engineDeferred) JasperNative.dispatchStart();
	}

	@Override
	protected void onResume() {
		super.onResume();
		hideSystemUI();
		if (engineDeferred) return;
		JasperPlatform.onResume(this);
		JasperNative.dispatchResume();
	}

	@Override
	protected void onPause() {
		if (!engineDeferred) JasperPlatform.onPause(this);
		super.onPause();
		if (!engineDeferred) JasperNative.dispatchPause();
	}

	@Override
	protected void onStop() {
		super.onStop();
		if (!engineDeferred) JasperNative.dispatchStop();
	}

	@Override
	protected void onDestroy() {
		if (!engineDeferred && !yielding) {
			JasperNative.dispatchDestroy(this);
			JasperPlatform.onDestroy(this);
		}
		// GameActivity's native onDestroy waits until this instance's native thread has returned:
		// after it, the engine run of the owner has ended (AndroidMain.cpp)
		super.onDestroy();
		live.remove(this);
		final boolean ranEngine = engineOwner == this;
		if (ranEngine) {
			engineOwner = null;
			startDeferredInstance();
		}
		endProcessAfterQuit(ranEngine);
	}

	// After the engine run (super.onDestroy waited for it) and the plugins' onDestroy. Posted: the
	// system hears of this destroy first, and a start already queued on the main thread (a relaunch
	// that raced the quit) makes its instance first, which keeps the process
	private void endProcessAfterQuit(final boolean ranEngine) {
		final boolean endProcessOnQuit = metaFlag("jasperengine.endProcessOnQuit", true);
		final String id = Integer.toHexString(System.identityHashCode(this));
		String stays = processStays(this, ranEngine, endProcessOnQuit);
		if (stays != null) {
			Log.i("JasperEngine", "MainActivity " + id + " destroyed: the process stays (" + stays + ")");
			return;
		}
		new Handler(Looper.getMainLooper()).post(new Runnable() {
			@Override public void run() {
				String now = processStays(MainActivity.this, ranEngine, endProcessOnQuit);
				if (now != null) {
					Log.i("JasperEngine", "MainActivity " + id + " destroyed: the process stays (" + now + ")");
					return;
				}
				Log.i("JasperEngine", "the game quit: its process ends (Player > Android > End Process On Quit)");
				endProcessNative();
			}
		});
	}

	// A yielding instance: its intent goes to the running game's plugins as onNewIntent (as a real
	// onNewIntent is dispatched: on the UI thread, before the activity resumes; the running activity's
	// own intent is left as it is), except the launcher's bare MAIN + LAUNCHER; the running one's task
	// comes to the front (AppTask.moveToFront: the app's own tasks, no permission); then it finishes in
	// onCreate, which Activity documents as never started or shown ("onDestroy() will be immediately
	// called after onCreate() without any of the rest of the activity lifecycle"). Alone in its task
	// (another task: a NEW_TASK | MULTIPLE_TASK start), the task goes too (finishAndRemoveTask: no empty
	// entry in Recents)
	@SuppressWarnings("deprecation")
	private void yieldTo(MainActivity owner) {
		Intent intent = getIntent();
		boolean bareLauncher = intent != null && Intent.ACTION_MAIN.equals(intent.getAction()) && intent.getData() == null
				&& (intent.getExtras() == null || intent.getExtras().isEmpty());
		if (intent != null && !bareLauncher) {
			Log.i("JasperEngine", "the second MainActivity's intent goes to the running game's plugins as a new intent: "
					+ intent.getAction() + (intent.getData() != null ? " " + intent.getData() : ""));
			JasperNative.dispatchNewIntent(intent);
		}
		if (owner.getTaskId() != getTaskId()) {
			ActivityManager manager = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
			if (manager != null) {
				try {
					List<ActivityManager.AppTask> tasks = manager.getAppTasks();
					for (ActivityManager.AppTask task : tasks) {
						ActivityManager.RecentTaskInfo info = task.getTaskInfo();
						// (RecentTaskInfo.id, taskId from API 29)
						int taskId = info == null ? -1 : (VERSION.SDK_INT >= VERSION_CODES.Q ? info.taskId : info.id);
						if (taskId == owner.getTaskId()) {
							task.moveToFront();
							break;
						}
					}
				} catch (RuntimeException e) {
					Log.w("JasperEngine", "could not bring the running game's task to the front: " + e);
				}
			}
		}
		if (isTaskRoot()) finishAndRemoveTask();
		else finish();
	}

	// ---- GameActivity's native entries: nothing for an instance with no native side (nativeFree)

	@Override
	protected long initializeNativeCode(String internalDataDir, String obbDir, String externalDataDir, AssetManager assetManager,
	                                    byte[] savedState, Configuration config) {
		// non-zero: GameActivity.onCreate refuses 0; never seen by native code (every entry below)
		if (noNativeSide) return -1;
		return super.initializeNativeCode(internalDataDir, obbDir, externalDataDir, assetManager, savedState, config);
	}
	@Override protected String getDlError() { return noNativeSide ? "" : super.getDlError(); }
	@Override protected void terminateNativeCode(long handle) { if (!noNativeSide) super.terminateNativeCode(handle); }
	@Override protected void onStartNative(long handle) { if (!noNativeSide) super.onStartNative(handle); }
	@Override protected void onResumeNative(long handle) { if (!noNativeSide) super.onResumeNative(handle); }
	@Override protected byte[] onSaveInstanceStateNative(long handle) { return noNativeSide ? null : super.onSaveInstanceStateNative(handle); }
	@Override protected void onPauseNative(long handle) { if (!noNativeSide) super.onPauseNative(handle); }
	@Override protected void onStopNative(long handle) { if (!noNativeSide) super.onStopNative(handle); }
	@Override protected void onConfigurationChangedNative(long handle, Configuration config) { if (!noNativeSide) super.onConfigurationChangedNative(handle, config); }
	@Override protected void onTrimMemoryNative(long handle, int level) { if (!noNativeSide) super.onTrimMemoryNative(handle, level); }
	@Override protected void onWindowFocusChangedNative(long handle, boolean focused) { if (!noNativeSide) super.onWindowFocusChangedNative(handle, focused); }
	@Override protected void onSurfaceCreatedNative(long handle, Surface surface) { if (!noNativeSide) super.onSurfaceCreatedNative(handle, surface); }
	@Override protected void onSurfaceChangedNative(long handle, Surface surface, int format, int width, int height) {
		if (!noNativeSide) super.onSurfaceChangedNative(handle, surface, format, width, height);
	}
	@Override protected void onSurfaceRedrawNeededNative(long handle, Surface surface) { if (!noNativeSide) super.onSurfaceRedrawNeededNative(handle, surface); }
	@Override protected void onSurfaceDestroyedNative(long handle) { if (!noNativeSide) super.onSurfaceDestroyedNative(handle); }
	@Override protected boolean onTouchEventNative(long handle, MotionEvent event, int pointerCount, int historySize, int deviceId,
	                                              int source, int action, long eventTime, long downTime, int flags, int metaState,
	                                              int actionButton, int buttonState, int classification, int edgeFlags, float xPrecision,
	                                              float yPrecision) {
		return !noNativeSide && super.onTouchEventNative(handle, event, pointerCount, historySize, deviceId, source, action, eventTime,
				downTime, flags, metaState, actionButton, buttonState, classification, edgeFlags, xPrecision, yPrecision);
	}
	@Override protected boolean onKeyDownNative(long handle, KeyEvent event) { return !noNativeSide && super.onKeyDownNative(handle, event); }
	@Override protected boolean onKeyUpNative(long handle, KeyEvent event) { return !noNativeSide && super.onKeyUpNative(handle, event); }
	@Override protected void onTextInputEventNative(long handle, com.google.androidgamesdk.gametextinput.State state) {
		if (!noNativeSide) super.onTextInputEventNative(handle, state);
	}
	@Override protected void setInputConnectionNative(long handle, com.google.androidgamesdk.gametextinput.InputConnection connection) {
		if (!noNativeSide) super.setInputConnectionNative(handle, connection);
	}
	@Override protected void onWindowInsetsChangedNative(long handle) { if (!noNativeSide) super.onWindowInsetsChangedNative(handle); }
	@Override protected void onContentRectChangedNative(long handle, int x, int y, int width, int height) {
		if (!noNativeSide) super.onContentRectChangedNative(handle, x, y, width, height);
	}
	@Override protected void onSoftwareKeyboardVisibilityChangedNative(long handle, boolean visible) {
		if (!noNativeSide) super.onSoftwareKeyboardVisibilityChangedNative(handle, visible);
	}
	@Override protected void onEditorActionNative(long handle, int action) { if (!noNativeSide) super.onEditorActionNative(handle, action); }

	// The newest deferred instance that is not going recreates itself and its replacement starts
	// the run (a recreate destroys first, then creates); older deferred ones were finished when it
	// came. No instance is recreated while a run may still be live.
	private static void startDeferredInstance() {
		for (int i = live.size() - 1; i >= 0; i--) {
			MainActivity next = live.get(i);
			if (next.engineDeferred && !next.isFinishing() && !next.isDestroyed()) {
				Log.i("JasperEngine", "the engine's MainActivity is destroyed: the waiting one starts it");
				next.recreate();
				return;
			}
		}
	}

	// deprecated in ComponentActivity, still what most SDKs need forwarded
	@SuppressWarnings("deprecation")
	@Override
	protected void onActivityResult(int requestCode, int resultCode, Intent data) {
		super.onActivityResult(requestCode, resultCode, data);
		if (!engineDeferred) JasperNative.dispatchActivityResult(requestCode, resultCode, data);
	}

	@SuppressWarnings("deprecation")
	@Override
	public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
		super.onRequestPermissionsResult(requestCode, permissions, grantResults);
		JasperPlatform.onRequestPermissionsResult(this, requestCode);
		if (!engineDeferred) JasperNative.dispatchRequestPermissionsResult(requestCode, permissions, grantResults);
	}

	@Override
	protected void onNewIntent(Intent intent) {
		super.onNewIntent(intent);
		if (!engineDeferred) JasperNative.dispatchNewIntent(intent);
	}

	@Override
	public void onWindowFocusChanged(boolean hasFocus) {
		super.onWindowFocusChanged(hasFocus);
		if (!engineDeferred) JasperNative.dispatchWindowFocusChanged(hasFocus);
	}

	@Override
	public void onConfigurationChanged(Configuration newConfig) {
		super.onConfigurationChanged(newConfig);
		if (engineDeferred) return;
		JasperPlatform.onConfigurationChanged(this);
		JasperNative.dispatchConfigurationChanged(newConfig);
	}

	// Device.onLowMemory (spec S56): RUNNING_LOW and above, and every level of an app in the
	// background (UI_HIDDEN only says the UI went away, not that memory is short). The game
	// thread sees the count change (NativeEngine::updateDeviceSignals).
	@Override
	public void onTrimMemory(int level) {
		super.onTrimMemory(level);
		if (level >= TRIM_MEMORY_RUNNING_LOW && level != TRIM_MEMORY_UI_HIDDEN) {
			JasperPlatform.trimMemoryCount++;
		}
	}

	// Player > Android > Fullscreen (android.fullscreen): the export writes false here for a game
	// that shows the system bars; its safe area then keeps clear of them too (safe-area spec 6.5).
	// Read once by the native side.
	public boolean isFullscreenGame() {
		return true;
	}

	public UserSettings getUserSettings() {
		return userSettings;
	}

	// Called from the native game thread (HTML UI copy/cut). The clip is set on the UI thread.
	public void setClipboardText(String text) {
		final String clipText = (text != null) ? text : "";
		runOnUiThread(new Runnable() {
			@Override public void run() {
				if (clipboard == null) return;
				try {
					clipboard.setPrimaryClip(ClipData.newPlainText("text", clipText));
				} catch (RuntimeException e) {
					Log.e("JasperEngine", "Failed to set clipboard text", e);
				}
			}
		});
	}

	// Called from the native game thread (HTML UI paste). Since Android 10 only the focused
	// app can read the clipboard; otherwise there is no clip and this returns "".
	public String getClipboardText() {
		if (clipboard == null) return "";
		try {
			ClipData clip = clipboard.getPrimaryClip();
			if (clip == null || clip.getItemCount() == 0) return "";
			CharSequence text = clip.getItemAt(0).coerceToText(this);
			return (text != null) ? text.toString() : "";
		} catch (RuntimeException e) {
			Log.e("JasperEngine", "Failed to get clipboard text", e);
			return "";
		}
	}
}
