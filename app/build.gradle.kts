plugins {
    id("com.android.application")
}

android {
    namespace = "com.crosspoint.reader"
    compileSdk = 37
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "com.crosspoint.reader"
        minSdk = 26
        targetSdk = 35
        versionCode = 4
        versionName = "2.1.0-android-0.4"

        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=Release")
                cppFlags += listOf("-O2")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../native/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    signingConfigs {
        create("release") {
            // Stable update key: every published APK must be signed with the same
            // key so Android's installer accepts it over the installed build.
            // CI may override with -PcrosspointKeystore / -PcrosspointStorePass ...
            val ksPath = (project.findProperty("crosspointKeystore") as String?) ?: "crosspoint-release.jks"
            storeFile = file(ksPath)
            storePassword = (project.findProperty("crosspointStorePass") as String?) ?: "crosspoint"
            keyAlias = (project.findProperty("crosspointKeyAlias") as String?) ?: "crosspoint"
            keyPassword = (project.findProperty("crosspointKeyPass") as String?) ?: "crosspoint"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("release")
        }
        debug {
            // Same update key as release: an adb-installed debug build can be
            // updated in place by a release APK from GitHub (and vice versa).
            signingConfig = signingConfigs.getByName("release")
        }
    }
}
