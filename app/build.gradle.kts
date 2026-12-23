plugins {
    id("com.android.application")
}

android {
    namespace = "app.gamedeck"
    compileSdk = 36

    defaultConfig {
        applicationId = "app.gamedeck"
        minSdk = 29
        targetSdk = 36
        // Android only updates an app to a higher version code, so it follows the CI run number.
        versionCode = 100 + (System.getenv("GITHUB_RUN_NUMBER")?.toInt() ?: 0)
        versionName = "0.2.0"
    }

    // Updates keep the app's data only when every build is signed with the same key.
    signingConfigs {
        System.getenv("SIGNING_KEYSTORE")?.let { path ->
            create("stable") {
                storeFile = file(path)
                storeType = "PKCS12"
                storePassword = System.getenv("SIGNING_PASSWORD")
                keyAlias = "gamedeck"
                keyPassword = System.getenv("SIGNING_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
            // Without the key (a fork, a local build) the APK cannot update an installed one.
            signingConfig = signingConfigs.findByName("stable") ?: signingConfigs.getByName("debug")
        }
    }
}

dependencies {
    implementation("com.google.zxing:core:3.5.4")
}
