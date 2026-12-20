// SPDX-License-Identifier: LGPL-2.1-or-later

import org.gradle.api.tasks.testing.Test

import java.io.BufferedInputStream
import java.io.File
import java.util.Properties

import org.gradle.api.GradleException

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// The release version has ONE home: the root CMakeLists.txt
// `project(hunmin LANGUAGES C VERSION x.y.z)` line. The Android homes derive
// from it -- a hand-edited versionName here disagreed with libhunmin's own
// string once already (docs/SPEC-RELEASE.md REL15, issue #374).
// versionCode is derived the same way: major*10000 + minor*100 + patch, so it
// is monotonic across a version bump and cannot be forgotten either.
val hunminProjectVersion: String = run {
    val cmake = rootProject.file("../../CMakeLists.txt")
    val match = Regex("""project\(\s*hunmin\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)""")
        .find(cmake.readText())
        ?: throw GradleException(
            "no project(hunmin ... VERSION x.y.z) line in ${cmake.path}"
        )
    match.groupValues[1]
}

fun hunminVersionCode(version: String): Int {
    val (major, minor, patch) = version.split('.').map { it.toInt() }
    return major * 10_000 + minor * 100 + patch
}

// FE25 build gate (default OFF, matching CMake's HUNMIN_SUGGESTION_RECORD). When
// OFF the suggestion-record source set is not compiled into the app at all, so the
// writer/key/ring markers are absent from default APKs; unit tests still
// compile the writer source into their own test classpath.
val hunminSuggestionRecordEnabled: Boolean = ((project.findProperty("hunminSuggestionRecord") as String?
    ?: System.getenv("HUNMIN_SUGGESTION_RECORD") ?: "0").toString())
    .equals("1", ignoreCase = true) ||
    (project.findProperty("hunminSuggestionRecord") as String? ?: System.getenv("HUNMIN_SUGGESTION_RECORD") ?: "0")
        .toString().equals("true", ignoreCase = true)

// The trace meta names the source revision the app was built from (issue #374,
// docs/trace-spec.md `meta.engine`). This is a BUILD-time task, not a
// configuration-time value: a stale Gradle daemon or a checkout after
// configuration must not leave the previous sha in the next APK. A tree with no
// .git says `unknown`; tracked modifications append `-dirty`. The file is
// written only when the value changes, so an unchanged build does not
// recompile every Kotlin TU.
val generateHunminBuildId by tasks.registering {
    val outDir = layout.buildDirectory.dir("generated/hunminBuildId/kotlin")
    outputs.dir(outDir)
    outputs.upToDateWhen { false }
    outputs.cacheIf { false }
    doLast {
        val repo = rootProject.file("../..")
        fun git(vararg args: String): String? = try {
            val process = ProcessBuilder("git", *args)
                .directory(repo)
                .redirectErrorStream(true)
                .start()
            val text = process.inputStream.bufferedReader().readText().trim()
            if (process.waitFor() == 0) text else null
        } catch (e: Exception) {
            null
        }
        val sha = git("rev-parse", "--verify", "HEAD")
            ?.takeIf { Regex("^[0-9a-fA-F]+$").matches(it) }
        val id = if (sha == null) {
            "unknown"
        } else {
            val dirty = git("status", "--porcelain", "--untracked-files=no")
            if (dirty.isNullOrEmpty()) sha else "$sha-dirty"
        }
        val file = outDir.get().file("org/hunmin/ime/HunminBuildId.kt").asFile
        file.parentFile.mkdirs()
        val content = """// Generated at build time by the generateHunminBuildId task -- do not edit.
package org.hunmin.ime

object HunminBuildId {
    const val VALUE: String = "$id"
}
"""
        if (!file.exists() || file.readText() != content) file.writeText(content)
    }
}
// FE25 build gate (default OFF, matching CMake's HUNMIN_SUGGESTION_RECORD): the
// generated flag and wiring reference SuggestionRecordWriter only when enabled, so
// the default app bytecode contains neither the writer class nor its markers.
val generateHunminSuggestionFlag by tasks.registering {
    val outDir = layout.buildDirectory.dir("generated/hunminSuggestionFlag/kotlin")
    val enabled = hunminSuggestionRecordEnabled
    inputs.property("enabled", enabled)
    outputs.dir(outDir)
    doLast {
        val flagFile = outDir.get().file("org/hunmin/ime/HunminSuggestionBuildFlag.kt").asFile
        flagFile.parentFile.mkdirs()
        val flagContent = """// Generated at build time by generateHunminSuggestionFlag -- do not edit.
package org.hunmin.ime

object HunminSuggestionBuildFlag {
    const val ENABLED: Boolean = $enabled
}
"""
        if (!flagFile.exists() || flagFile.readText() != flagContent) flagFile.writeText(flagContent)
        val wireFile = outDir.get().file("org/hunmin/ime/HunminSuggestionWiring.kt").asFile
        val wireContent = if (enabled) """// Generated at build time by generateHunminSuggestionFlag -- do not edit.
package org.hunmin.ime

import java.io.File
import java.util.concurrent.Executors

internal fun createSuggestionRecordIntegration(dir: File, enabled: Boolean): SuggestionRecordIntegration? {
    val writer = SuggestionRecordWriter(dir, enabled)
    val executor = Executors.newSingleThreadExecutor()
    val ingestHandle = longArrayOf(0L)
    var ingestModel = ""
    val sink: (List<SuggestionRecord>) -> Boolean = { records ->
        val task = java.util.concurrent.Callable<Boolean> {
            val model = ingestModelVersion(records)
            if (model.isEmpty()) return@Callable false
            if (ingestHandle[0] != 0L && ingestModel != model) {
                SuggestionIngestJni.free(ingestHandle[0])
                ingestHandle[0] = 0L
            }
            if (ingestHandle[0] == 0L) {
                val key = writer.keyForIngest() ?: return@Callable false
                try {
                    ingestHandle[0] = SuggestionIngestJni.open(dir.absolutePath, model, key)
                } finally {
                    key.fill(0)
                }
                if (ingestHandle[0] == 0L) return@Callable false
                if (SuggestionIngestJni.load(ingestHandle[0], System.currentTimeMillis().toULong()) < 0)
                    return@Callable false
                ingestModel = model
            }
            if (SuggestionIngestJni.round(ingestHandle[0], records.toTypedArray()) != 0)
                return@Callable false
            SuggestionIngestJni.commit(ingestHandle[0], System.currentTimeMillis().toULong()) == 0
        }
        try {
            executor.submit(task).get()
        } catch (e: Exception) {
            false
        }
    }
    writer.setSink(sink)
    return object : SuggestionRecordIntegration {
        override fun setSecureField(secure: Boolean) { writer.setSecureField(secure) }
        override fun ingest() { writer.ingest(writer.ingestSink) }
        override fun timerTick() { writer.ingest(writer.ingestSink) }
        override fun shutdown() {
            writer.shutdown()
            try {
                executor.submit {
                    if (ingestHandle[0] != 0L) {
                        SuggestionIngestJni.free(ingestHandle[0])
                        ingestHandle[0] = 0L
                    }
                }.get()
            } catch (_: Exception) {}
            executor.shutdown()
        }
    }
}
""" else """// Generated at build time by generateHunminSuggestionFlag -- do not edit.
package org.hunmin.ime

import java.io.File

internal fun createSuggestionRecordIntegration(dir: File, enabled: Boolean): SuggestionRecordIntegration? = null
"""
        if (!wireFile.exists() || wireFile.readText() != wireContent) wireFile.writeText(wireContent)
    }
}
tasks.named("preBuild") { dependsOn(generateHunminSuggestionFlag) }
tasks.matching { it.name.matches(Regex("compile.*Kotlin")) }.configureEach {
    dependsOn(generateHunminSuggestionFlag)
}

// The build id is generated by the task above; keep the preBuild edge too.
tasks.named("preBuild") { dependsOn(generateHunminBuildId) }
// preBuild is an ancestor of every variant's compile, but the Kotlin source
// that references HunminBuildId is compiled by a task whose only guaranteed
// ordering is against preBuild; make the dependency explicit on every variant.
tasks.matching { it.name.matches(Regex("compile.*Kotlin")) }.configureEach {
    dependsOn(generateHunminBuildId)
}

// The engine's tables ship as APK assets, and they ship from ONE place: the
// repo's libhunmin/data. Copying them into frontends/android/ would be a second
// copy of the normative layout definitions -- the exact thing AGENTS.md's
// "layouts are data, never code" rule exists to prevent, because a stale copy
// under frontends/ would type the wrong Korean while every host test stayed
// green. So assets are synced from the source tree at build time and nothing
// under src/main/assets/data is ever committed.
val syncHunminDataInstaller by tasks.registering(Sync::class) {
    from(rootProject.file("../../libhunmin/data")) {
        exclude("krdict/**")
        // B11 licence/AI-Hub gate: candidate data is not packaged until the
        // maintainer records the licence/provenance ruling.
        exclude("candidate/**")
    }
    into(layout.projectDirectory.dir("src/main/assets/data"))
}

// The sync has to feed the task that PACKAGES assets, and that is
// mergeDebugAssets -- not preBuild. Wiring it to preBuild alone (as a first
// revision did) left the APK with zero assets while every build reported
// success: the Sync task ran, wrote into src/main/assets/, and nothing had
// declared that directory as an input, so the files were never packaged. That
// produced a 950 KB APK that installs, starts, and then reports "no layout
// tables extracted" on a device.
// Depends on both because the same source set is read by the debug and
// release variants, and only one of them is built per invocation.
listOf("mergeDebugAssets", "mergeReleaseAssets").forEach { name ->
    tasks.matching { it.name == name }.configureEach {
        dependsOn(syncHunminDataInstaller)
    }
}
tasks.named("preBuild") { dependsOn(syncHunminDataInstaller) }

// The JNI CMake (src/main/cpp/CMakeLists.txt) links an IMPORTED prebuilt
// libhunmin.so that tools/build-android.sh produces; without it configure
// fails CMakeLists.txt:74 ("Build it first: ./tools/build-android.sh ...").
// Before this block the two stages were glued only by that prose: `gradlew
// assembleDebug` on a fresh tree ran the CXX configure against a missing .so
// and the failure surfaced as a misleading "C compiler identification is
// Clang 18.0.4" process exception. Now the engine build IS a Gradle task,
// and every task that runs the app-level CMake (configure + build, both
// variants) cannot start before the engine .so for that ABI exists.
//
// build-android.sh keeps its own configure semantics deliberately (one dir
// per ABI -- its header explains why a shared dir cannot be made safe): this
// wiring does not fold the engine into the app's CMake, it just orders the
// two stages. The Exec tasks are left WITHOUT outputs declarations on
// purpose: caching on the .so mtime would skip the rebuild whenever
// libhunmin sources changed without moving the .so; the script's own
// incremental ninja rebuild is cheap, so re-running it is the safe default.
val hunminAbis = listOf("x86_64", "arm64-v8a") // keep in one place: abiFilters + jniLibs srcDirs below
// The repo root is two levels above rootProject.projectDir (= frontends/android).
val hunminRepoRoot = rootProject.projectDir.parentFile.parentFile

hunminAbis.forEach { abi ->
    tasks.register<Exec>("buildHunmin$abi") {
        group = "hunmin"
        description = "Build libhunmin.so for $abi (tools/build-android.sh)"
        workingDir = hunminRepoRoot
        val buildArgs = mutableListOf("bash", "tools/build-android.sh", abi, "24")
        if (hunminSuggestionRecordEnabled) buildArgs.add("--suggestion-record")
        commandLine(buildArgs)
        // Env-dependent build (SDK/NDK/toolchain live in the caller's env):
        // never rank as UP-TO-DATE against a stale environment.
        environment(System.getenv())
        environment("ANDROID_HOME", System.getenv("ANDROID_HOME") ?: "")
        environment("HUNMIN_SUGGESTION_RECORD", if (hunminSuggestionRecordEnabled) "1" else "0")
    }
}

tasks.matching { it.name.startsWith("configureCMake") || it.name.startsWith("buildCMake") }
    .configureEach {
        hunminAbis.firstOrNull { name.contains(it) }?.let { abi ->
            dependsOn("buildHunmin$abi")
        }
    }

android {
    namespace = "org.hunmin.ime"
    compileSdk = 35

    // THE NDK VERSION, PINNED AT THE `android` LEVEL, NOT INSIDE defaultConfig.
    //
    // AGP with no ndkVersion scans $ANDROID_HOME/ndk/* and takes what it finds.
    // On a GitHub ubuntu-24.04 runner that directory holds BOTH
    // 27.3.13750724 (what this repo builds against -- tools/build-android.sh,
    // docs/ENVIRONMENT.md) and 26.1.10909125. Which one AGP hands the NDK
    // toolchain file is directory order, not configuration.
    //
    // Measured 2026-10-14, issue #59's CI run: the linux job's tier-C Android
    // conformance tests failed with
    //   [CXX1101] NDK at /usr/local/lib/android/sdk/ndk/26.1.10909125
    //   did not have a source.properties file
    // -- 11 tests, 456 s of test time, all engine-android-conformance-*. They
    // had passed in the run before it, and what changed is that they now run on
    // a job where engine-android-e1 (a full Gradle configure) does not populate
    // ~/.gradle first.
    //
    // The placement is load-bearing, and getting it wrong is silent. A first
    // attempt put `version = "27.3.13750724"` inside the `ndk { }` block under
    // defaultConfig. That reads as correct and is not: measured on this host,
    // `./gradlew :app:properties` reports `version: 27.3.13750724`, so the DSL
    // property is accepted, while the CXX build model
    // (build/intermediates/cxx/*/logs/*/build_model.json) reports
    // `"ndkVersion": null` and `--info` shows
    // `-DCMAKE_TOOLCHAIN_FILE=…/ndk/26.1.10909125/build/cmake/android.toolchain.cmake`
    // regardless of whether ANDROID_NDK is exported. `android.ndkVersion` is
    // the property externalNativeBuild actually resolves.
    //
    // Deliberately NOT left to the ANDROID_NDK environment variable, which
    // tools/build-android.sh and the android-release job export: a build that
    // depends on an exported variable is green in the job that exports it and
    // broken in the one that does not, which is exactly the failure above.
    ndkVersion = "27.3.13750724"

    defaultConfig {
        applicationId = "org.hunmin.ime"
        // minSdk 24, not 21: tools/build-android.sh has cross-compiled the core
        // at API 24 since 2026-10-03 and that is the level the shipped .so was
        // actually built and exercised against on the emulator (tier E0). Going
        // lower would mean a .so nobody has ever run.
        minSdk = 24
        targetSdk = 35
        versionCode = hunminVersionCode(hunminProjectVersion)
        versionName = hunminProjectVersion

        externalNativeBuild {
            cmake {
                // The JNI shim is tiny and links against nothing but libhunmin
                // and libc, so the build-type flags that matter are the NDK
                // defaults; nothing here needs -O3 tuning or LTO.
                arguments += listOf("-DANDROID_STL=none")
                arguments += if (hunminSuggestionRecordEnabled) {
                    listOf("-DHUNMIN_SUGGESTION_RECORD=ON")
                } else {
                    listOf("-DHUNMIN_SUGGESTION_RECORD=OFF")
                }
            }
        }

        ndk {
            // Deliberately NOT the default all-four set. x86_64 is the
            // emulator (tier E2) and arm64-v8a is real devices; see
            // gradle.properties.
            abiFilters += setOf("x86_64", "arm64-v8a")
        }

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    // release signing (P6): the keystore config lives in gitignored
    // local.properties (frontends/android/local.properties); nothing in this
    // file hardcodes a host path. When local.properties is absent (e.g. a
    // fresh clone) a throwaway release keystore is generated at build time,
    // the same route tools/build-release.sh and the CI android-release job
    // take. B8 (issue #1) is resolved: no host path in this file.
    signingConfigs {
        create("release") {
            // rootProject.projectDir is frontends/android/ (settings.gradle.kts
            // lives there), so "local.properties" resolves to the shared file
            // regardless of the module working directory.
            val localPropertiesFile = rootProject.file("local.properties")
            val localProperties = Properties().apply {
                if (localPropertiesFile.exists()) {
                    localPropertiesFile.inputStream().use { load(it) }
                }
            }
            // Values read from local.properties (all default to empty).
            var configuredStoreFile = localProperties.getProperty("storeFile") ?: ""
            var configuredStorePassword = localProperties.getProperty("storePassword") ?: ""
            var configuredKeyPassword = localProperties.getProperty("keyPassword") ?: ""
            var configuredKeyAlias = localProperties.getProperty("keyAlias") ?: ""

            // CI/script override: a generated keystore is handed to Gradle via
            // the environment (ci.yml android-release, tools/build-release.sh).
            val ciStore = System.getenv("HUNMIN_RELEASE_STORE")
            if (ciStore != null && File(ciStore).exists()) {
                storeFile = file(ciStore)
                storePassword = "android"
                keyPassword = "android"
                keyAlias = "hunmin"
            } else if (configuredStoreFile.isNotBlank() && File(configuredStoreFile).exists()) {
                storeFile = file(configuredStoreFile)
                storePassword = configuredStorePassword
                keyPassword = configuredKeyPassword
                keyAlias = configuredKeyAlias
            } else {
                // No keystore available: generate a throwaway release key so
                // assembleRelease runs end-to-end locally and in CI (build only,
                // not a releasable signature).
                val ks = rootProject.file("build/release-ci.keystore")
                val ksDir = ks.parentFile
                if (ksDir != null && !ksDir.exists()) {
                    ksDir.mkdirs()
                }
                // Both modules (app, keymaps) resolve to the SAME keystore path,
                // and both signingConfigs blocks are evaluated during
                // configuration -- before any task runs. Generating
                // unconditionally made the second module's keytool fail with
                // "alias <hunmin> already exists" (CI run 38416072671). A
                // keystore already on disk is reused: the passwords and alias
                // below are fixed, so reuse is safe.
                if (!ks.exists()) {
                    var generated = false
                    try {
                        val pb = ProcessBuilder(
                            "keytool", "-genkeypair",
                            "-keystore", ks.absolutePath,
                            "-storepass", "android", "-alias", "hunmin",
                            "-keypass", "android", "-keyalg", "RSA", "-keysize", "2048",
                            "-validity", "10000",
                            "-dname", "CN=hunmin-CI,O=hunmin,L=CI,C=KR"
                        ).redirectErrorStream(true)
                        val process = pb.start()
                        val output = BufferedInputStream(process.inputStream).reader().readText()
                        if (process.waitFor() != 0) {
                            throw GradleException("keytool failed: $output")
                        }
                        generated = true
                    } catch (e: Exception) {
                        throw GradleException("cannot generate throwaway keystore: ${e.message}", e)
                    }
                    if (!generated) {
                        throw GradleException("keytool unavailable; set HUNMIN_RELEASE_STORE or local.properties")
                    }
                }
                storeFile = ks
                storePassword = "android"
                keyPassword = "android"
                keyAlias = "hunmin"
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            proguardFiles("proguard-rules.pro")
            // Apply the release signing configuration so release APKs can be
            // installed on emulators/physical devices that do not have a
            // custom debug keystore mapped.
            signingConfig = signingConfigs.getByName("release")
        }
        debug {
            // debuggable so that tier E can drive the engine via logcat/IM
            isJniDebuggable = true
            /* #312 usability evaluation on a daily-driver phone: the trace
             * sinks are debuggable-guarded (a released IME must not accept a
             * broadcast that turns on file writing), so evaluation needs a
             * DEBUG build — but the phone carries the release-signed install,
             * and a signature change means uninstall, which wipes the
             * evaluator's settings on every iteration. Opt-in: sign the
             * debuggable build with the release key so it updates in place.
             * Default unchanged; the guard stays (this build IS debuggable).
             *
             *   HUNMIN_DEBUG_RELEASE_SIGNED=1 ./gradlew :app:assembleDebug
             */
            if (System.getenv("HUNMIN_DEBUG_RELEASE_SIGNED") == "1") {
                signingConfig = signingConfigs.getByName("release")
            }
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }

    sourceSets {
        getByName("main") {
            // Generated at build time: org.hunmin.ime.HunminBuildId (issue #374).
            java.srcDir(layout.buildDirectory.dir("generated/hunminBuildId/kotlin"))
            java.srcDir(layout.buildDirectory.dir("generated/hunminSuggestionFlag/kotlin"))
            if (hunminSuggestionRecordEnabled) java.srcDir("src/suggestionRecord/java")
            // The engine's data ships inside the APK as assets. libhunmin's
            // loader is a filesystem layout scanner -- it opens <dir>/compose/
            // and <dir>/layouts/*.json with opendir/fopen -- so the service
            // must extract them to filesDir before the first hunmin_ctx_new().
            // See HunminDataInstaller.install().
            assets.srcDirs("src/main/assets")
            // One source dir per ABI build dir, because
            // tools/build-android.sh writes to build-android/<abi>/jniLibs/<abi>/libhunmin.so
            // and AGP wants <a jniLibs root>/<abi>/libhunmin.so.
            val suggestionDir = if (hunminSuggestionRecordEnabled) "build-android-suggestion" else "build-android"
            hunminAbis.forEach { abi ->
                jniLibs.srcDir(rootProject.file("../../$suggestionDir/$abi/jniLibs"))
            }
        }
        getByName("test") {
            java.srcDirs("src/test/java")
            // Unit tests pin the writer even when the app build gate is OFF.
            if (!hunminSuggestionRecordEnabled) java.srcDir("src/suggestionRecord/java")
        }
        getByName("androidTest") {
            java.srcDirs("src/androidTest/java")
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    packaging {
        jniLibs {
            // libhunmin.so is built by the CMake path (tools/build-android.sh),
            // not by AGP. Keep it uncompressed: a compressed .so cannot be
            // mmap'd straight out of the APK on pre-Android-11
            // extraction-free installs, and extractNativeLibs=false means the
            // loader maps it in place.
            useLegacyPackaging = false
        }
    }

    testOptions {
        unitTests {
            // Android framework methods return defaults instead of throwing
            // "Stub!" -- needed because InputMethodService and View are only
            // ever touched by androidTest, and a unit test constructing one
            // would otherwise die on the first call.
            isReturnDefaultValues = true

            // The test JVM does NOT inherit the shell environment, so
            // HUNMIN_JNI_LIB (which points at the HOST build of the JNI shim --
            // a JVM cannot dlopen an Android .so) has to be handed over
            // explicitly. Without this every test's assumeTrue fails, Gradle
            // reports BUILD SUCCESSFUL, and the run measures nothing; that is
            // what tools/android-unit.sh exists to catch.
            all {
                it.environment("HUNMIN_JNI_LIB", System.getenv("HUNMIN_JNI_LIB") ?: "")
                // rootProject.projectDir IS frontends/android, so the repo root
                // is two levels up, not one. Getting this wrong by a level made
                // every test skip on a missing data/ dir, invisibly.
                it.environment("HUNMIN_REPO_ROOT", rootProject.projectDir.parentFile.parentFile.absolutePath)
                // THE critical line, and the reason the suite reported 17/17
                // SKIPPED while looking perfectly green. Unit tests compile
                // against the module's own classes, and without this the main
                // source set -- where HunminNativeBridge, HunminAdapter and HunminKeyRegistry
                // live -- is not on the test classpath. So every @Before died
                // with NoClassDefFoundError, and JUnit 4 records an
                // initialisation error in @Before as a SKIPPED test, not a
                // failure. tools/android-unit.sh catches the skips; this line
                // is what makes them not happen.
                it.dependsOn(
                    tasks.named("compileDebugKotlin"),
                    tasks.named("mergeDebugJavaResource"),
                )
                // Put the main classes on the test classpath so the real
                // HunminAdapter/HunminKeyRegistry/HunminNativeBridge are under test rather
                // than missing. Kotlin's output dir is fixed for AGP builds, so
                // name it directly instead of asking the task for its
                // destinationDirectory (which a KotlinCompile task does not
                // expose in the version AGP 8.6 pins).
                it.classpath += files(
                    layout.buildDirectory.dir("tmp/kotlin-classes/debug"),
                    layout.buildDirectory.dir("intermediates/javac/debug/classes"),
                    layout.buildDirectory.dir("intermediates/compile_and_runtime_not_namespaced_r_class_jar/debug/processDebugResources/R.jar"),
                )
            }
        }
    }
}

dependencies {
    // Deliberately tiny. An IME needs the platform's InputConnection and
    // nothing else; anything in here is either a keymap we already proved we
    // do not need (a keymap would bypass libhunmin entirely, which is the one
    // thing P5 must not do) or a compileSdk convenience that costs method count
    // for nothing.
    implementation("androidx.core:core:1.13.1")
    implementation("androidx.appcompat:appcompat:1.6.1")

    testImplementation("junit:junit:4.13.2")
    // SymbolScreen.kt parses the app-read keypad asset with the platform's
    // org.json (no runtime dependency added). On the unit-test JVM the
    // android.jar org.json is a stub, and isReturnDefaultValues=true would
    // make every parse silently answer null/0 -- a green run measuring
    // nothing, the exact shape tools/android-unit.sh exists to catch. The
    // real implementation on the TEST classpath is what makes
    // SymbolScreenTest parse the same bytes the device will.
    testImplementation("org.json:json:20240303")

    androidTestImplementation("androidx.test.ext:junit:1.2.1")
    androidTestImplementation("androidx.test:runner:1.6.2")
    androidTestImplementation("androidx.test:rules:1.6.1")
    androidTestImplementation("androidx.test.espresso:espresso-core:3.5.1")
    androidTestImplementation("androidx.test.espresso:espresso-contrib:3.5.1")
    androidTestImplementation("androidx.test.uiautomator:uiautomator:2.3.0")
    androidTestImplementation("androidx.test.espresso:espresso-intents:3.5.1")
}

// Artifact naming (issue: app-release.apk says nothing about what it is).
// Every build, from the IDE or from tools/build-release.sh, lands in the
// variant's output dir as hunmin-<versionName>[-<buildType>].apk — the product
// name and the version are the two facts a file that leaves this tree has to
// carry. Readers glob rather than hardcode, so a version bump needs no edit:
//   release -> hunmin-0.3.0.apk
//   debug   -> hunmin-0.3.0-debug.apk
// VariantOutputImpl is AGP's own implementation type; the public
// VariantOutput interface has no outputFileName setter as of 8.6.
androidComponents {
    onVariants { variant ->
        variant.outputs.forEach { output ->
            val impl = output as? com.android.build.api.variant.impl.VariantOutputImpl
                ?: return@forEach
            val versioned = "hunmin-${output.versionName.get()}"
            impl.outputFileName.set(
                when {
                    variant.buildType == "release" -> "$versioned.apk"
                    else -> "$versioned-${variant.buildType}.apk"
                }
            )
        }
    }
}
