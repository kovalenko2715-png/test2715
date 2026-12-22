package com.jasperengine.acfour;

import android.util.Log;

import com.jasperengine.localsdk.LocalSdk;

// S103 AC4: a Java plugin on the local AAR (libs/localsdk.aar), called from Lua with Native.call("JavaCounter", "count", text)
public class JavaCounter {
    public static int count(String text) {
        int count = text.length() + LocalSdk.version();
        Log.i("JasperAC4", "JavaCounter.count " + count);
        return count;
    }
}
