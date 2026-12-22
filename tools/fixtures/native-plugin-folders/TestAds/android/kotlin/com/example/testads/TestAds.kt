package com.example.testads

import com.google.gson.Gson

// Native.call("TestAds", "describe"): the Maven dependency's classes are on the classpath
object TestAds {
    @JvmStatic
    fun describe(): String = Gson().toJson(mapOf("sdk" to "TestAds"))
}
