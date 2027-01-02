plugins {
    id("com.android.application")
}

// Single source of the app/firmware version string. It must equal the GitHub
// release tag, because OtaUpdater::isUpdateNewer() compares the latest release
// tag against CROSSPOINT_VERSION compiled into the native library. Override
// with -PcrosspointVersion=<tag> (the release workflow passes the tag).
val cpVersion = (project.findProperty("crosspointVersion") as String?) ?: "2.2.2-android"

android {
    namespace = "com.crosspoint.reader"
    compileSdk = 37
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "com.crosspoint.reader"
        minSdk = 26
        targetSdk = 35
        // Bump on every release: Android's installer requires a non-decreasing
        // versionCode to update an installed build.
        versionCode = 7
        versionName = cpVersion

        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=Release",
                        "-DCROSSPOINT_VERSION=$cpVersion")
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
