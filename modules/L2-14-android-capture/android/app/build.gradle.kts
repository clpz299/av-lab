plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.avlab.capture"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.avlab.capture"
        minSdk = 21
        targetSdk = 34
        versionCode = 1
        versionName = "1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.appcompat:appcompat:1.7.0")

    // 采集与硬编均使用 Android 平台 API（Camera2 / MediaCodec / MediaMuxer），无需额外三方依赖。
    // 如需编码为 MP4 落盘，用 android.media.MediaMuxer；如需推流可后续接入 RTMP/SRT。
}
