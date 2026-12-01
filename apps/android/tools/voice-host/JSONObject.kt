package org.json

// Only the empty interaction snapshot is needed; resource parsing must fail loudly.
class JSONObject(private val text: String) {
    fun optBoolean(name: String): Boolean = text.contains("\"$name\":true")
    fun optLong(name: String): Long = 0
    fun optString(name: String): String = ""
    fun getJSONArray(name: String): JSONArray = error("not a resource test")
    fun getString(name: String): String = error("not a resource test")
    fun getLong(name: String): Long = error("not a resource test")
}
