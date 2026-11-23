plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.lingtouch.companion"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.lingtouch.companion"
        minSdk = 29  // startForeground(id, notification, type) 需要 API 29
        targetSdk = 35
        versionCode = 14
        versionName = "1.3.1-logs"
        externalNativeBuild { cmake { arguments += "-DANDROID_STL=c++_shared" } }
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

    ndkVersion = "27.0.12077973"

    androidResources { noCompress += "onnx" }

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

// CPU execution only; no NNAPI/FP16 path so replay and deployment use the same graph.
dependencies { implementation("com.microsoft.onnxruntime:onnxruntime-android:1.20.0") }
