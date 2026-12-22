-- The editor's and the desktop's answer for the Android-only plugin (plugins/native/android)
local JavaCounter = {}
function JavaCounter.count(text) return -#text end
return JavaCounter
