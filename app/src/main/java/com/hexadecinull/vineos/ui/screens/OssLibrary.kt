package com.hexadecinull.vineos.ui.screens

import com.hexadecinull.vineos.R

enum class LicenseType(val displayName: String, val rawResId: Int) {
    APACHE_2_0("Apache License 2.0", R.raw.license_apache_2_0),
    BSD_3_CLAUSE("BSD 3-Clause License", R.raw.license_bsd_3_clause),
    BSD_2_CLAUSE("BSD 2-Clause License", R.raw.license_bsd_2_clause),
}

data class OssLibrary(val name: String, val license: LicenseType, val url: String)

val ossLibraries = listOf(
    OssLibrary("Kotlin", LicenseType.APACHE_2_0, "https://github.com/JetBrains/kotlin"),
    OssLibrary("Kotlin Coroutines", LicenseType.APACHE_2_0, "https://github.com/Kotlin/kotlinx.coroutines"),
    OssLibrary("Kotlin Serialization", LicenseType.APACHE_2_0, "https://github.com/Kotlin/kotlinx.serialization"),
    OssLibrary("AndroidX Core", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX Lifecycle", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX Activity", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("Jetpack Compose", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX Navigation", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX Room", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX DataStore", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("AndroidX ProfileInstaller", LicenseType.APACHE_2_0, "https://github.com/androidx/androidx"),
    OssLibrary("Dagger / Hilt", LicenseType.APACHE_2_0, "https://github.com/google/dagger"),
    OssLibrary("OkHttp", LicenseType.APACHE_2_0, "https://github.com/square/okhttp"),
    OssLibrary("Coil", LicenseType.APACHE_2_0, "https://github.com/coil-kt/coil"),
    OssLibrary("AndroidHiddenApiBypass", LicenseType.APACHE_2_0, "https://github.com/LSPosed/AndroidHiddenApiBypass"),
    OssLibrary("Android Open Source Project (AVF)", LicenseType.APACHE_2_0, "https://source.android.com"),
    OssLibrary("crosvm", LicenseType.BSD_3_CLAUSE, "https://crosvm.dev"),
    OssLibrary("LZ4 block format", LicenseType.BSD_2_CLAUSE, "https://github.com/lz4/lz4"),
)
