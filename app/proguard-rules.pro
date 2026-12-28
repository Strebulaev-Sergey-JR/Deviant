# JavaSteam, protobuf and the crypto provider are found by reflection. Of JavaSteam, and of the
# thousands of messages that Steam has, only what the app can come to use stays, each class whole.
-keepclassmembers class in.dragonbra.** { *; }
-keepnames class in.dragonbra.** { *; }
-keep class com.google.protobuf.** { *; }
-keep class org.bouncycastle.jcajce.provider.** { *; }
-keep class org.bouncycastle.jce.provider.** { *; }
-keep class com.github.luben.zstd.** { *; }
# Wine's display driver finds this class and its functions by name.
-keep class app.amphora.sdk.internal.driver.WineDriver { *; }
# Desktop-only and optional classes the libraries mention but never load here.
-dontwarn java.awt.**
-dontwarn javax.naming.**
-dontwarn javax.management.**
-dontwarn java.lang.management.**
-dontwarn org.slf4j.**
-dontwarn org.spongycastle.**
# The network engine of JavaSteam's web socket connection is found as a service.
-keep class io.ktor.client.engine.** { *; }
# The archive library finds its functions by the names of this class and of its methods.
-keep class app.gamedeck.local.NativeArchive { native <methods>; }
# libtorrent's native code and these classes call each other by name.
-keep class org.libtorrent4j.swig.** { *; }
