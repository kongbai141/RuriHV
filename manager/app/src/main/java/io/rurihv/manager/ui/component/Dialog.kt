package io.rurihv.manager.ui.component

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import io.rurihv.manager.R
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.async
import kotlinx.coroutines.launch

interface DialogHandle {
    val isShown: Boolean
    fun show()
    fun hide()
}

interface LoadingDialogHandle : DialogHandle {
    suspend fun <R> withLoading(block: suspend () -> R): R
}

interface ConfirmDialogHandle : DialogHandle {
    fun showConfirm(
        title: String,
        content: String,
        onConfirm: () -> Unit,
    )
}

private open class BaseDialogHandle(
    protected val visible: MutableState<Boolean>,
    protected val scope: CoroutineScope,
) : DialogHandle {
    override val isShown: Boolean
        get() = visible.value

    override fun show() {
        scope.launch { visible.value = true }
    }

    override fun hide() {
        scope.launch { visible.value = false }
    }
}

@Composable
fun rememberLoadingDialog(): LoadingDialogHandle {
    val visible = remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()

    if (visible.value) {
        Dialog(
            onDismissRequest = {},
            properties = DialogProperties(
                dismissOnBackPress = false,
                dismissOnClickOutside = false,
            ),
        ) {
            Surface(
                modifier = Modifier.size(96.dp),
                shape = RoundedCornerShape(12.dp),
            ) {
                Box(contentAlignment = Alignment.Center) {
                    CircularProgressIndicator()
                }
            }
        }
    }

    return remember {
        object : BaseDialogHandle(visible, scope), LoadingDialogHandle {
            override suspend fun <R> withLoading(block: suspend () -> R): R = scope.async {
                try {
                    visible.value = true
                    block()
                } finally {
                    visible.value = false
                }
            }.await()
        }
    }
}

@Composable
fun rememberConfirmDialog(): ConfirmDialogHandle {
    val visible = rememberSaveable { mutableStateOf(false) }
    val titleState = rememberSaveable { mutableStateOf("") }
    val contentState = rememberSaveable { mutableStateOf("") }
    val actionRef = remember { mutableStateOf<(() -> Unit)?>(null) }
    val scope = rememberCoroutineScope()

    if (visible.value) {
        AlertDialog(
            onDismissRequest = { visible.value = false },
            containerColor = androidx.compose.material3.MaterialTheme.colorScheme.surfaceBright,
            title = { Text(text = titleState.value) },
            text = { Text(text = contentState.value) },
            confirmButton = {
                TextButton(
                    onClick = {
                        visible.value = false
                        actionRef.value?.invoke()
                    },
                ) {
                    Text(text = stringResource(R.string.dialog_ok))
                }
            },
            dismissButton = {
                TextButton(onClick = { visible.value = false }) {
                    Text(text = stringResource(R.string.dialog_cancel))
                }
            },
        )
    }

    return remember {
        object : BaseDialogHandle(visible, scope), ConfirmDialogHandle {
            override fun showConfirm(title: String, content: String, onConfirm: () -> Unit) {
                titleState.value = title
                contentState.value = content
                actionRef.value = onConfirm
                show()
            }
        }
    }
}

@Composable
fun rememberCustomDialog(
    composable: @Composable (dismiss: () -> Unit) -> Unit,
): DialogHandle {
    val visible = rememberSaveable { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    if (visible.value) {
        composable { visible.value = false }
    }
    return remember { BaseDialogHandle(visible, scope) }
}
