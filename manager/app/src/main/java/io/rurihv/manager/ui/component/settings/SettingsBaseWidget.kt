package io.rurihv.manager.ui.component.settings

import androidx.compose.animation.core.spring
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.contentColorFor
import androidx.compose.runtime.Composable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.rurihv.manager.ui.component.settings.material3internal.rememberAnimatedShape

val LocalSegmentedItemShape = compositionLocalOf<RoundedCornerShape> { RoundedCornerShape(16.dp) }

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun SettingsBaseWidget(
    modifier: Modifier = Modifier,
    icon: ImageVector? = null,
    iconColor: Color? = null,
    iconSize: Dp = 24.dp,
    iconPlaceholder: Boolean = false,
    title: String,
    description: String? = null,
    enabled: Boolean = true,
    selected: Boolean = false,
    isError: Boolean = false,
    containerColor: Color? = null,
    onClick: (() -> Unit)? = null,
    onLongClick: (() -> Unit)? = null,
    leadingContent: (@Composable () -> Unit)? = null,
    foreContent: (@Composable RowScope.() -> Unit)? = null,
    descriptionColumnContent: (@Composable ColumnScope.() -> Unit)? = null,
    trailingContent: (@Composable BoxScope.(interactionSource: MutableInteractionSource) -> Unit)? = null,
) {
    val haptic = LocalHapticFeedback.current
    val interactionSource = remember { MutableInteractionSource() }
    val isPressed by interactionSource.collectIsPressedAsState()
    val baseShape = LocalSegmentedItemShape.current
    val clickable = onClick != null || onLongClick != null
    val targetShape = if (isPressed && clickable) RoundedCornerShape(16.dp) else baseShape
    val animatedShape: Shape = rememberAnimatedShape(
        currentShape = targetShape,
        animationSpec = spring(dampingRatio = 0.75f, stiffness = 700f),
    )

    val bgColor = containerColor ?: when {
        isError -> MaterialTheme.colorScheme.errorContainer
        selected -> MaterialTheme.colorScheme.primaryContainer
        else -> MaterialTheme.colorScheme.surfaceBright
    }
    val fgColor = MaterialTheme.colorScheme.contentColorFor(bgColor)
    val resolvedIconColor = iconColor ?: fgColor
    val descColor = when {
        isError && containerColor == null -> MaterialTheme.colorScheme.onErrorContainer.copy(alpha = 0.85f)
        containerColor != null || selected -> fgColor.copy(alpha = 0.85f)
        else -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    val contentAlpha = if (enabled) 1f else 0.38f

    val rowModifier = modifier
        .fillMaxWidth()
        .heightIn(min = if (description == null && descriptionColumnContent == null) 56.dp else 70.dp)
        .clip(animatedShape)
        .then(
            if (clickable) {
                Modifier.combinedClickable(
                    enabled = enabled,
                    interactionSource = interactionSource,
                    indication = LocalIndication.current,
                    onClick = { onClick?.invoke() },
                    onLongClick = onLongClick?.let { cb ->
                        {
                            haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                            cb()
                        }
                    },
                )
            } else {
                Modifier
            },
        )

    Surface(
        modifier = rowModifier,
        color = bgColor,
        contentColor = fgColor,
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp, vertical = 12.dp)
                .alpha(contentAlpha),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Row(
                modifier = Modifier.weight(1f),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (leadingContent != null) {
                    leadingContent()
                    Spacer(modifier = Modifier.width(14.dp))
                } else if (icon != null || iconPlaceholder) {
                    Box(
                        modifier = Modifier.size(24.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        if (icon != null) {
                            Icon(
                                imageVector = icon,
                                contentDescription = null,
                                tint = resolvedIconColor,
                                modifier = Modifier.size(iconSize),
                            )
                        }
                    }
                    Spacer(modifier = Modifier.width(14.dp))
                }
                Column {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            text = title,
                            style = MaterialTheme.typography.titleMedium,
                            color = fgColor,
                        )
                        foreContent?.invoke(this)
                    }
                    if (!description.isNullOrEmpty()) {
                        Text(
                            text = description,
                            style = MaterialTheme.typography.bodyMedium,
                            color = descColor,
                        )
                    }
                    descriptionColumnContent?.invoke(this)
                }
            }

            if (trailingContent != null) {
                Spacer(modifier = Modifier.width(12.dp))
                Box(contentAlignment = Alignment.Center) {
                    trailingContent(interactionSource)
                }
            }
        }
    }
}
