plugins {
    id("com.android.application")
}

val isTermuxHost = System.getProperty("user.home")?.contains("com.agy") == true ||
    file("/data/user/0/com.agy").exists()

val localGameActivityPrefabDir: String? = if (isTermuxHost) {
    gradle.gradleUserHomeDir.resolve("caches")
        .walkTopDown()
        .maxDepth(9)
        .firstOrNull { it.isDirectory && it.path.endsWith("games-activity-4.4.2/prefab/modules/game-activity") }
        ?.absolutePath
} else {
    null
}

android {
    namespace = "com.g68.engine"
    compileSdk = 36
    buildToolsVersion = "37.0.0"
    ndkVersion = "29.0.14206865"

    defaultConfig {
        applicationId = "com.g68.engine"
        minSdk = 28
        targetSdk = 36
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                val cmakeArgs = mutableListOf(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_PLATFORM=android-28"
                )
                if (localGameActivityPrefabDir != null) {
                    cmakeArgs += "-DG68_GAME_ACTIVITY_PREFAB=$localGameActivityPrefabDir"
                }
                arguments += cmakeArgs
            }
        }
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

    buildFeatures {
        prefab = !isTermuxHost || localGameActivityPrefabDir == null
    }

    externalNativeBuild {
        cmake {
            path = file("../../CMakeLists.txt")
        }
    }
}

dependencies {
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.games:games-activity:4.4.2")
}
