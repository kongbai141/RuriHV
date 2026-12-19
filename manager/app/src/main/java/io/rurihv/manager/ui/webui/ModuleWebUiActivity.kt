package io.rurihv.manager.ui.webui

import android.annotation.SuppressLint
import android.os.Bundle
import android.view.ViewGroup
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.outlined.ArrowBack
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.viewinterop.AndroidView
import io.rurihv.manager.data.FrameworkRepository
import io.rurihv.manager.data.InstalledAppRepository
import io.rurihv.manager.ui.theme.RuriHvTheme
import kotlinx.serialization.json.Json
import org.koin.android.ext.android.inject
import java.io.ByteArrayInputStream

class ModuleWebUiActivity : ComponentActivity() {
    private val repository: FrameworkRepository by inject()
    private val installedAppRepository: InstalledAppRepository by inject()
    private val json: Json by inject()

    @OptIn(ExperimentalMaterial3Api::class)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        val moduleId = intent?.getStringExtra(EXTRA_MODULE_ID)?.trim().orEmpty()
        val moduleTitle = intent?.getStringExtra(EXTRA_MODULE_TITLE)?.trim().orEmpty().ifEmpty { moduleId }
        if (moduleId.isEmpty()) {
            finish()
            return
        }

        setContent {
            RuriHvTheme {
                val colorScheme = MaterialTheme.colorScheme
                val monetCss = remember(colorScheme) { buildMonetCssVariables(colorScheme) }

                Scaffold(
                    containerColor = MaterialTheme.colorScheme.surfaceContainer,
                    topBar = {
                        TopAppBar(
                            colors = androidx.compose.material3.TopAppBarDefaults.topAppBarColors(
                                containerColor = MaterialTheme.colorScheme.surfaceContainer,
                                scrolledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
                            ),
                            title = { Text(text = moduleTitle) },
                            navigationIcon = {
                                IconButton(onClick = { finish() }) {
                                    Icon(
                                        imageVector = Icons.AutoMirrored.Outlined.ArrowBack,
                                        contentDescription = "Back",
                                    )
                                }
                            },
                        )
                    },
                ) { innerPadding ->
                    ModuleWebViewContainer(
                        moduleId = moduleId,
                        monetCss = monetCss,
                        repository = repository,
                        installedAppRepository = installedAppRepository,
                        json = json,
                        modifier = Modifier
                            .fillMaxSize()
                            .padding(innerPadding),
                    )
                }
            }
        }
    }

    companion object {
        const val EXTRA_MODULE_ID = "module_id"
        const val EXTRA_MODULE_TITLE = "module_title"
        const val WEBUI_HOST = "mui.rurihv.local"
    }
}

@SuppressLint("SetJavaScriptEnabled")
@Composable
private fun ModuleWebViewContainer(
    moduleId: String,
    monetCss: String,
    repository: FrameworkRepository,
    installedAppRepository: InstalledAppRepository,
    json: Json,
    modifier: Modifier = Modifier,
) {
    val jsInterface = remember(moduleId) {
        RuriHvJsInterface(
            moduleId = moduleId,
            repository = repository,
            installedAppRepository = installedAppRepository,
            json = json,
        )
    }

    var createdWebView: WebView? = null
    DisposableEffect(moduleId) {
        onDispose {
            createdWebView?.destroy()
        }
    }

    AndroidView(
        modifier = modifier,
        factory = { ctx ->
            WebView(ctx).apply {
                createdWebView = this
                layoutParams = ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT,
                )
                settings.apply {
                    javaScriptEnabled = true
                    domStorageEnabled = true
                    allowFileAccess = false
                    allowContentAccess = false
                    cacheMode = WebSettings.LOAD_NO_CACHE
                }
                addJavascriptInterface(jsInterface, "rurihv")
                webViewClient = object : WebViewClient() {
                    override fun shouldInterceptRequest(
                        view: WebView?,
                        request: WebResourceRequest?,
                    ): WebResourceResponse? {
                        val url = request?.url ?: return null
                        if (url.host != ModuleWebUiActivity.WEBUI_HOST) return null
                        val file = repository.moduleStorage.resolveWebRootFile(
                            modId = moduleId,
                            requestPath = url.path ?: "/index.html",
                        ) ?: return WebResourceResponse(
                            "text/plain",
                            "UTF-8",
                            404,
                            "Not Found",
                            emptyMap(),
                            ByteArrayInputStream(ByteArray(0)),
                        )

                        val mime = guessMimeType(file.name)
                        if (mime == "text/html") {
                            val rawHtml = file.readText()
                            val styleTag = "<style id=\"rurihv-monet\">$monetCss</style>"
                            val injected = if (rawHtml.contains("</head>", ignoreCase = true)) {
                                rawHtml.replaceFirst("</head>", "$styleTag</head>", ignoreCase = true)
                            } else {
                                styleTag + rawHtml
                            }
                            return WebResourceResponse(
                                mime,
                                "UTF-8",
                                ByteArrayInputStream(injected.toByteArray(Charsets.UTF_8)),
                            )
                        }
                        return WebResourceResponse(mime, "UTF-8", file.inputStream())
                    }
                }
                loadUrl("https://${ModuleWebUiActivity.WEBUI_HOST}/index.html")
            }
        },
    )
}

private fun guessMimeType(name: String): String {
    val ext = name.substringAfterLast('.', "").lowercase()
    return when (ext) {
        "html", "htm" -> "text/html"
        "css" -> "text/css"
        "js", "mjs" -> "application/javascript"
        "json" -> "application/json"
        "svg" -> "image/svg+xml"
        "png" -> "image/png"
        "jpg", "jpeg" -> "image/jpeg"
        "woff2" -> "font/woff2"
        else -> "application/octet-stream"
    }
}

private fun Color.toCssHex(): String {
    val argb = toArgb()
    return String.format("#%06x", argb and 0xFFFFFF)
}

private fun buildMonetCssVariables(cs: ColorScheme): String = """
    :root {
      --primaryColor: ${cs.primary.toCssHex()};
      --onPrimaryColor: ${cs.onPrimary.toCssHex()};
      --primaryContainer: ${cs.primaryContainer.toCssHex()};
      --onPrimaryContainer: ${cs.onPrimaryContainer.toCssHex()};
      --background: ${cs.surfaceContainer.toCssHex()};
      --surfaceBright: ${cs.surfaceBright.toCssHex()};
      --surfaceContainer: ${cs.surfaceContainer.toCssHex()};
      --surfaceContainerHigh: ${cs.surfaceContainerHighest.toCssHex()};
      --onSurface: ${cs.onSurface.toCssHex()};
      --onSurfaceVariant: ${cs.onSurfaceVariant.toCssHex()};
    }
""".trimIndent()
