package io.rurihv.manager.ui.component.settings

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyItemScope
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.rurihv.manager.ui.theme.ScreenEdgePadding

inline fun <T> LazyListScope.lazySegmentedColumn(
    items: List<T>,
    title: String? = null,
    noinline key: ((index: Int, item: T) -> Any)? = null,
    itemSpacing: Dp = 2.dp,
    crossinline itemContent: @Composable LazyItemScope.(index: Int, item: T) -> Unit,
) {
    if (!title.isNullOrEmpty()) {
        item {
            Text(
                text = title,
                style = MaterialTheme.typography.titleSmall,
                color = MaterialTheme.colorScheme.primary,
                modifier = Modifier.padding(
                    top = 12.dp,
                    start = ScreenEdgePadding + 8.dp,
                    end = ScreenEdgePadding,
                    bottom = 8.dp,
                ),
            )
        }
    }

    items(
        count = items.size,
        key = if (key != null) { index: Int -> key(index, items[index]) } else null,
    ) { index ->
        val topRadius = if (index == 0) 16.dp else 5.dp
        val bottomRadius = if (index == items.lastIndex) 16.dp else 5.dp
        val shape = RoundedCornerShape(
            topStart = topRadius,
            topEnd = topRadius,
            bottomStart = bottomRadius,
            bottomEnd = bottomRadius,
        )
        Box(
            modifier = Modifier
                .padding(top = if (index == 0) 0.dp else itemSpacing)
                .padding(horizontal = ScreenEdgePadding),
        ) {
            CompositionLocalProvider(LocalSegmentedItemShape provides shape) {
                itemContent(index, items[index])
            }
        }
    }
}
