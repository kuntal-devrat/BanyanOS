# VineOS release-build R8 rules, only what is specific to VineOS.

# JNI: native methods are looked up by name, so their classes and signatures must survive obfuscation.
-keepclasseswithmembernames class * {
    native <methods>;
}
-keep class com.hexadecinull.vineos.native.VineRuntime { *; }

# kotlinx.serialization: keep the generated serializers and the model classes they reflect over.
-keepattributes *Annotation*, InnerClasses
-if @kotlinx.serialization.Serializable class **
-keepclassmembers class <1> {
    static <1>$Companion Companion;
}
-if @kotlinx.serialization.Serializable class ** {
    static **$* *;
}
-keepclassmembers class <1>$<3> {
    kotlinx.serialization.KSerializer serializer(...);
}
-if @kotlinx.serialization.Serializable class ** {
    public static ** INSTANCE;
}
-keepclassmembers class <1> {
    public static <1> INSTANCE;
    kotlinx.serialization.KSerializer serializer(...);
}
-keep,includedescriptorclasses class com.hexadecinull.vineos.data.models.**$$serializer { *; }
-keepclassmembers class com.hexadecinull.vineos.data.models.** {
    *** Companion;
}
-keepclasseswithmembers class com.hexadecinull.vineos.data.models.** {
    kotlinx.serialization.KSerializer serializer(...);
}

# Room entities, DAOs and the TypeConverter functions Room calls by reflection.
-keep class com.hexadecinull.vineos.data.models.VMInstance { *; }
-keepclassmembers class com.hexadecinull.vineos.data.repository.VineConverters {
    @androidx.room.TypeConverter <methods>;
}

# Standard OkHttp and Okio suppressions for platform detection classes R8 cannot resolve.
-dontwarn okhttp3.internal.platform.**
-dontwarn org.conscrypt.**
-dontwarn org.bouncycastle.**
-dontwarn org.openjsse.**

# Coil optional dependencies (Sketch, GIF, video) that this app does not include.
-dontwarn coil.**

# Keep enum valueOf and values for Room converters and Compose when checks.
-keepclassmembers enum com.hexadecinull.vineos.data.models.** {
    public static **[] values();
    public static ** valueOf(java.lang.String);
}
