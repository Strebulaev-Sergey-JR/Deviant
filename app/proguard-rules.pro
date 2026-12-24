# JavaSteam, protobuf and the crypto provider are found by reflection.
-keep class in.dragonbra.** { *; }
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
