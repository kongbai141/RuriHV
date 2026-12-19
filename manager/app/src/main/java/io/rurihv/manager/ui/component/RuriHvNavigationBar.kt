package io.rurihv.manager.ui.component

import androidx.annotation.StringRes
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp

data class NavTabSpec(
    @param:StringRes val labelRes: Int,
    val icon: ImageVector,
    val badgeCount: Int = 0,
)

@Composable
fun RuriHVBottomBar(
    tabs: List<NavTabSpec>,
    selectedIndex: Int,
    floatingStyle: Boolean,
    showBadges: Boolean,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    if (floatingStyle) {
        FloatingCapsuleBar(
            tabs = tabs,
            selectedIndex = selectedIndex,
            showBadges = showBadges,
            onSelect = onSelect,
            modifier = modifier,
        )
    } else {
        NavigationBar(
            modifier = modifier,
            containerColor = MaterialTheme.colorScheme.surfaceContainer,
            tonalElevation = 0.dp,
        ) {
            tabs.forEachIndexed { index, tab ->
                val selected = selectedIndex == index
                val label = stringResource(tab.labelRes)
                NavigationBarItem(
                    selected = selected,
                    onClick = { onSelect(index) },
                    icon = {
                        BadgedBox(
                            badge = {
                                NavCountBadge(count = tab.badgeCount, visible = showBadges)
                            },
                        ) {
                            Icon(
                                imageVector = tab.icon,
                                contentDescription = label,
                            )
                        }
                    },
                    label = {
                        Text(
                            text = label,
                            style = MaterialTheme.typography.labelMedium,
                            maxLines = 1,
                            softWrap = false,
                            overflow = TextOverflow.Visible,
                        )
                    },
                    alwaysShowLabel = false,
                )
            }
        }
    }
}

@Composable
private fun FloatingCapsuleBar(
    tabs: List<NavTabSpec>,
    selectedIndex: Int,
    showBadges: Boolean,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val itemWidth = 76.dp
    val itemHeight = 56.dp
    val barPad = 4.dp
    val barWidth = barPad * 2 + itemWidth * tabs.size
    val navBottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()

    val indicatorOffset by animateDpAsState(
        targetValue = itemWidth * selectedIndex,
        animationSpec = spring(
            dampingRatio = 0.82f,
            stiffness = Spring.StiffnessMediumLow,
        ),
        label = "floating_nav_offset",
    )

    Box(
        modifier = modifier
            .fillMaxWidth()
            .padding(bottom = navBottom + 12.dp),
        contentAlignment = Alignment.Center,
    ) {
        Surface(
            modifier = Modifier
                .width(barWidth)
                .height(itemHeight + barPad * 2),
            shape = RoundedCornerShape(50.dp),
            color = MaterialTheme.colorScheme.surfaceBright,
            shadowElevation = 8.dp,
            tonalElevation = 2.dp,
        ) {
            Box(
                modifier = Modifier.padding(barPad),
            ) {
                Box(
                    modifier = Modifier
                        .offset(x = indicatorOffset)
                        .width(itemWidth)
                        .fillMaxHeight()
                        .padding(horizontal = 2.dp)
                        .clip(RoundedCornerShape(46.dp))
                        .background(MaterialTheme.colorScheme.secondaryContainer),
                )

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    tabs.forEachIndexed { index, tab ->
                        val selected = selectedIndex == index
                        val label = stringResource(tab.labelRes)
                        val contentColor = if (selected) {
                            MaterialTheme.colorScheme.onSecondaryContainer
                        } else {
                            MaterialTheme.colorScheme.onSurfaceVariant
                        }
                        Column(
                            modifier = Modifier
                                .width(itemWidth)
                                .fillMaxHeight()
                                .clip(RoundedCornerShape(46.dp))
                                .clickable(
                                    interactionSource = remember { MutableInteractionSource() },
                                    indication = null,
                                    onClick = { onSelect(index) },
                                ),
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.Center,
                        ) {
                            BadgedBox(
                                badge = {
                                    NavCountBadge(count = tab.badgeCount, visible = showBadges)
                                },
                            ) {
                                Icon(
                                    imageVector = tab.icon,
                                    contentDescription = label,
                                    tint = contentColor,
                                    modifier = Modifier.size(22.dp),
                                )
                            }
                            Text(
                                text = label,
                                style = MaterialTheme.typography.labelSmall.copy(
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                ),
                                color = contentColor,
                                maxLines = 1,
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun NavCountBadge(
    count: Int,
    visible: Boolean,
) {
    AnimatedVisibility(
        visible = visible && count > 0,
        enter = fadeIn(),
        exit = fadeOut(),
    ) {
        Badge(
            containerColor = MaterialTheme.colorScheme.primary,
            contentColor = MaterialTheme.colorScheme.onPrimary,
        ) {
            Text(text = count.toString())
        }
    }
}
