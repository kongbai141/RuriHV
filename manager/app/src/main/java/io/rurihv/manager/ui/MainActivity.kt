package io.rurihv.manager.ui

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import io.rurihv.manager.ui.screen.MainScreen
import io.rurihv.manager.ui.theme.RuriHvTheme

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            RuriHvTheme {
                MainScreen()
            }
        }
    }
}
