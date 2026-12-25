plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.lingtouch.companion"
    compileSdk = 35
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = "com.lingtouch.companion"
        minSdk = 29  // startForeground(id, notification, type) 需要 API 29
        targetSdk = 35
        versionCode = 2
        versionName = "0.1.1"
        externalNativeBuild {
            cmake {
                arguments += "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON"
            }
        }
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
    }

    // 核心（core/、perception/native/、agent/native/）和 libusb 由这份 CMake 一起编进来
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }


    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

kotlin {
    compilerOptions {
        jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
    }
}

// Only consume headers. The bundled speech runtime implements API 22.
val ortHeaders by configurations.creating
dependencies {
    ortHeaders("com.microsoft.onnxruntime:onnxruntime-android:1.22.0@aar")
}
val unpackOrtHeaders by tasks.registering(Sync::class) {
    from({ zipTree(ortHeaders.singleFile) }) { include("headers/**") }
    into(layout.buildDirectory.dir("ort"))
}
tasks.configureEach {
    if (name.startsWith("configureCMake") || name.startsWith("buildCMake") || name == "preBuild")
        dependsOn(unpackOrtHeaders)
}
