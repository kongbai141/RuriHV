package io.rurihv.manager.ui.component.settings

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.key
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import io.rurihv.manager.ui.theme.ScreenEdgePadding

@DslMarker
annotation class SegmentedColumnDsl

@Immutable
data class SegmentedItemEntry(
    val key: Any,
    val content: @Composable () -> Unit,
)

@SegmentedColumnDsl
class SegmentedColumnScope {
    val entries = mutableListOf<SegmentedItemEntry>()

    fun item(
        key: Any? = null,
        content: @Composable () -> Unit,
    ) {
        entries.add(
            SegmentedItemEntry(
                key = key ?: entries.size,
                content = content,
            ),
        )
    }
}

@Composable
fun SegmentedColumn(
    modifier: Modifier = Modifier,
    title: String = "",
    contentPadding: PaddingValues = PaddingValues(horizontal = ScreenEdgePadding, vertical = 8.dp),
    content: SegmentedColumnScope.() -> Unit,
) {
    val scope = SegmentedColumnScope().apply(content)
    val items = scope.entries
    if (items.isEmpty()) return

    Column(modifier = modifier.padding(contentPadding)) {
        if (title.isNotEmpty()) {
            Text(
                text = title,
                style = MaterialTheme.typography.titleSmall,
                color = MaterialTheme.colorScheme.primary,
                modifier = Modifier.padding(start = 8.dp, top = 4.dp, bottom = 8.dp),
            )
        }
        items.forEachIndexed { index, entry ->
            key(entry.key) {
                val topRadius = if (index == 0) 16.dp else 5.dp
                val bottomRadius = if (index == items.lastIndex) 16.dp else 5.dp
                val shape = RoundedCornerShape(
                    topStart = topRadius,
                    topEnd = topRadius,
                    bottomStart = bottomRadius,
                    bottomEnd = bottomRadius,
                )
                Box(modifier = Modifier.padding(top = if (index == 0) 0.dp else 2.dp)) {
                    CompositionLocalProvider(LocalSegmentedItemShape provides shape) {
                        entry.content()
                    }
                }
            }
        }
    }
}
