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
        versionCode = 1
        versionName = "0.1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
            // Test builds only: a release key replaces this before the first public release.
            signingConfig = signingConfigs.getByName("debug")
        }
    }
}
