package android.content

import android.content.res.AssetManager
import java.io.File

// No model installation in this lifecycle test; fail if it is accidentally used.
class Context {
    companion object { var permission = 0 }
    val filesDir: File get() = error("not a resource installation test")
    val assets: AssetManager get() = error("not a resource installation test")
    fun checkSelfPermission(name: String): Int = permission
}
