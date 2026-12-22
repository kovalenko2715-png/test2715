-- The editor's and the desktop's answer for the Android-only plugin (plugins/native/android)
local KotlinGreeter = {}
function KotlinGreeter.greet(name) return "{\"hello\":\"" .. name .. "\",\"mock\":true}" end
return KotlinGreeter
