# JavaSteam, protobuf and the crypto provider are found by reflection. Of the thousands of messages
# that Steam has, only those that the app can come to send or read stay, each of them whole.
-keep class !in.dragonbra.javasteam.protobufs.**,!in.dragonbra.javasteam.rpc.**,in.dragonbra.** { *; }
-keepclassmembers class in.dragonbra.javasteam.protobufs.** { *; }
-keepclassmembers class in.dragonbra.javasteam.rpc.** { *; }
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
