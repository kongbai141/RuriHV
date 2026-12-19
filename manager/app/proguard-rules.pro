-keep class io.rurihv.manager.data.RuriHvNative { *; }
-keep class io.rurihv.manager.ui.webui.RuriHvJsInterface { *; }
-keepclassmembers class * {
    @android.webkit.JavascriptInterface <methods>;
}
-keep class io.rurihv.manager.domain.model.** { *; }
-keep,includedescriptorclasses class io.rurihv.manager.domain.model.**$$serializer { *; }
-keepattributes *Annotation*, InnerClasses
-keepclassmembers class * {
    @kotlinx.serialization.Serializable *;
}
-keepclassmembers class **$Companion {
    kotlinx.serialization.KSerializer serializer(...);
}
