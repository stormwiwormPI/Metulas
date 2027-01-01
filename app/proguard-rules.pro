# Metulas R8 Full Obfuscation, Shrinking & Anti-Decompilation Rules
-optimizationpasses 5
-overloadaggressively
-allowaccessmodification
-flattenpackagehierarchy 'o'
-repackageclasses 'o'
-renamesourcefileattribute ''
-dontwarn com.oculus.**

# Keep Android Manifest entrypoints only
-keep public class com.stormwiwormpi.metulas.MainActivity {
    public *;
}
-keep public class com.stormwiwormpi.metulas.OverlayActivity
-keep public class com.stormwiwormpi.metulas.RestartActivity
-keep public class com.stormwiwormpi.metulas.NotifListener
-keep public class com.stormwiwormpi.metulas.ReturnService
-keep public class com.stormwiwormpi.metulas.CaptureService
-keep public class com.stormwiwormpi.metulas.PartyService
-keep public class com.stormwiwormpi.metulas.AppCloserService
-keep public class com.stormwiwormpi.metulas.ApkProvider
-keep public class com.stormwiwormpi.metulas.BootReceiver
# not in the manifest, but created by Android all the same: its constructor has to stay
-keep public class com.stormwiwormpi.metulas.PhoneVr { public <init>(); }
-keep public class com.stormwiwormpi.metulas.HostActivity
-keep public class com.stormwiwormpi.metulas.HostStart
# games inside Metulas: Android calls the first, the menu library (xr_shim.cpp) looks for the second
-keepclassmembers class com.stormwiwormpi.metulas.GameHost$Starter { *** execStartActivity(...); }
-keepclassmembers class com.stormwiwormpi.metulas.GameHost$Ctx { static int asMetulas; }
-keep public class com.stormwiwormpi.metulas.WindowLink
-keep public class com.stormwiwormpi.metulas.WindowServer {
    public static void main(java.lang.String[]);
}

# Keep WebView @JavascriptInterface bridge methods (MetulasXR)
-keepclassmembers class * {
    @android.webkit.JavascriptInterface <methods>;
}
-keepattributes *Annotation*

# Keep R$* resource constants for getIdentifier() lookups
-keepclassmembers class com.stormwiwormpi.metulas.R$* {
    public static <fields>;
}

# Keep native methods if any
-keepclasseswithmembernames,includedescriptorclasses class * {
    native <methods>;
}

# Keep LiteRT / TFLite runtime + JNI classes used by ML hand tracking
-keep class org.tensorflow.lite.** { *; }
-dontwarn org.tensorflow.lite.**
-dontwarn org.checkerframework.**
