package com.jasperengine.acfour

import android.util.Log
import com.google.gson.Gson

// S103 AC4: a Kotlin plugin on a Maven dependency (gson), called from Lua with Native.call("KotlinGreeter", "greet", name)
object KotlinGreeter {
    @JvmStatic
    fun greet(name: String): String {
        val json = Gson().toJson(mapOf("hello" to name))
        Log.i("JasperAC4", "KotlinGreeter.greet $json")
        return json
    }
}
