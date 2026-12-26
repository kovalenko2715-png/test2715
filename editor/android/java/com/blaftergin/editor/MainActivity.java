package com.blaftergin.editor;

import com.jaspergameengine.jasperengine.JasperPlatform;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.WindowManager;

import androidx.activity.OnBackPressedCallback;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import com.google.androidgamesdk.GameActivity;

// The BlaftErgin Editor's activity: a plain GameActivity host for the editor library
// (libjasperengine-editor.so, whose android_main is BackendAndroid.cpp). Unlike the
// player's MainActivity it carries no engine-run guard, no native plugins and no user
// settings: the editor session runs once per process and ends the process with it.
// JasperPlatform (the shared device-services Java side) is reused unchanged.
public class MainActivity extends GameActivity {

	// Load the editor native library (BackendAndroid.cpp's android_main):
	static {
		System.loadLibrary("jasperengine-editor");
	}

	private ClipboardManager clipboard;

	// BackendAndroid.cpp: Back becomes Escape in the editor (its popups, menus and
	// text fields already speak Escape; there is no "back navigation" to pop out of)
	private native void onBackPressedNative();

	@Override
	protected void onCreate(Bundle savedInstanceState) {
		clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);

		// immersive, behind the cutout (as the player): the editor wants the whole surface
		WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
		hideSystemUI();

		// Android 16 no longer sends Back as a key: the callback is the back button now
		getOnBackPressedDispatcher().addCallback(this, new OnBackPressedCallback(true) {
			@Override
			public void handleOnBackPressed() {
				onBackPressedNative();
			}
		});

		super.onCreate(savedInstanceState);

		// again after attaching (the first call may precede the window's): the
		// system bars must not stay up as a black strip over the editor
		hideSystemUI();

		// display rotation and device orientation listeners (HostServices)
		JasperPlatform.onCreate(this);
	}

	@Override
	public void onWindowFocusChanged(boolean hasFocus) {
		super.onWindowFocusChanged(hasFocus);
		if (hasFocus) hideSystemUI();
	}

	@Override
	protected void onResume() {
		super.onResume();
		hideSystemUI();
		JasperPlatform.onResume(this);
	}

	@Override
	protected void onPause() {
		JasperPlatform.onPause(this);
		super.onPause();
	}

	@Override
	protected void onDestroy() {
		JasperPlatform.onDestroy(this);
		// GameActivity's native onDestroy waits for the editor thread, which exits
		// the process as its session ends (BackendAndroid.cpp)
		super.onDestroy();
	}

	@Override
	public void onConfigurationChanged(Configuration newConfig) {
		super.onConfigurationChanged(newConfig);
		JasperPlatform.onConfigurationChanged(this);
	}

	private void hideSystemUI() {
		getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
			getWindow().getAttributes().layoutInDisplayCutoutMode
					= WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
		}
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
			WindowInsetsControllerCompat controller =
					WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView());
			controller.hide(WindowInsetsCompat.Type.systemBars());
			controller.setSystemBarsBehavior(
					WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
		} else {
			getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN,
					WindowManager.LayoutParams.FLAG_FULLSCREEN);
		}
	}

	// HostServices.setKeepScreenOn, on the UI thread (called from the editor thread)
	public void setKeepScreenOnNative(boolean on) {
		runOnUiThread(new Runnable() {
			@Override public void run() {
				if (on) {
					getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
				} else {
					getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
				}
			}
		});
	}

	// Called from the native editor thread (ImGui clipboard). The clip is set on the UI thread.
	public void setClipboardText(String text) {
		final String clipText = (text != null) ? text : "";
		runOnUiThread(new Runnable() {
			@Override public void run() {
				if (clipboard == null) return;
				try {
					clipboard.setPrimaryClip(ClipData.newPlainText("text", clipText));
				} catch (RuntimeException e) {
					Log.e("BlaftErginEditor", "Failed to set clipboard text", e);
				}
			}
		});
	}

	// Called from the native editor thread (ImGui paste). Since Android 10 only the focused
	// app can read the clipboard; otherwise there is no clip and this returns "".
	public String getClipboardText() {
		if (clipboard == null) return "";
		try {
			ClipData clip = clipboard.getPrimaryClip();
			if (clip == null || clip.getItemCount() == 0) return "";
			CharSequence text = clip.getItemAt(0).coerceToText(this);
			return (text != null) ? text.toString() : "";
		} catch (RuntimeException e) {
			Log.e("BlaftErginEditor", "Failed to get clipboard text", e);
			return "";
		}
	}
}
