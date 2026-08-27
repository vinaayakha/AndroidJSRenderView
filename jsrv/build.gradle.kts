plugins {
    alias(libs.plugins.android.library)
    alias(libs.plugins.kotlin.android)
}

android {
    namespace = "dev.jsrv"
    compileSdk = 36
    ndkVersion = "28.2.13676358"

    defaultConfig {
        minSdk = 24
        consumerProguardFiles("consumer-rules.pro")

        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    // 16KB pages are mandatory for Android 15+ devices.
                    "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON",
                )
            }
        }
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64")
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
        debug {
            // Keep the native symbols locally; the release AAR ships stripped.
            isJniDebuggable = true
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }

    sourceSets["main"].java.srcDirs("src/main/kotlin")

    packaging {
        jniLibs.useLegacyPackaging = false
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.lifecycle.runtime)
    implementation(libs.okhttp)
    compileOnly(libs.androidx.recyclerview)

    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.test.junit)
}

// ---------------------------------------------------------------------------
// The JS runtime layer (mini-DOM, window, history) is written in runtime-js/
// and bundled into assets. Building it here keeps the AAR self-contained.
// ---------------------------------------------------------------------------
fun findNode(): String {
    // Gradle's Exec bypasses the shell, so a shell-managed node (nvm, asdf)
    // is not on the inherited PATH. Look in the usual places before failing.
    val candidates = listOf(
        System.getenv("JSRV_NODE"),
        "/opt/homebrew/bin/node",
        "/usr/local/bin/node",
        "/usr/bin/node",
    ).filterNotNull()
    candidates.firstOrNull { File(it).canExecute() }?.let { return it }
    return System.getenv("PATH").orEmpty().split(File.pathSeparator)
        .map { File(it, "node") }
        .firstOrNull { it.canExecute() }
        ?.absolutePath
        ?: error("node not found; set JSRV_NODE to its path")
}

val buildJsRuntime = tasks.register<Exec>("buildJsRuntime") {
    val runtimeDir = rootProject.file("runtime-js")
    workingDir = runtimeDir
    inputs.dir(runtimeDir.resolve("src"))
    inputs.file(runtimeDir.resolve("build.mjs"))
    outputs.file(layout.projectDirectory.file("src/main/assets/jsrv-runtime.js"))
    commandLine(findNode(), "build.mjs")
}

tasks.named("preBuild") { dependsOn(buildJsRuntime) }
