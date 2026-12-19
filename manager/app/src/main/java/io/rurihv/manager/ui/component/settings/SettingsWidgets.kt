package io.rurihv.manager.ui.component.settings

import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.twotone.Check
import androidx.compose.material.icons.twotone.ChevronRight
import androidx.compose.material.icons.twotone.Close
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.unit.dp

@Composable
fun SettingsSwitchWidget(
    icon: ImageVector? = null,
    title: String,
    description: String? = null,
    enabled: Boolean = true,
    checked: Boolean,
    leadingContent: (@Composable () -> Unit)? = null,
    descriptionColumnContent: (@Composable ColumnScope.() -> Unit)? = null,
    onCheckedChange: (Boolean) -> Unit,
) {
    SettingsBaseWidget(
        modifier = Modifier.semantics(mergeDescendants = true) {
            role = Role.Switch
            toggleableState = if (checked) ToggleableState.On else ToggleableState.Off
        },
        icon = icon,
        leadingContent = leadingContent,
        title = title,
        description = description,
        enabled = enabled,
        descriptionColumnContent = descriptionColumnContent,
        onClick = {
            if (enabled) {
                onCheckedChange(!checked)
            }
        },
    ) { interactionSource ->
        Switch(
            modifier = Modifier.clearAndSetSemantics {},
            enabled = enabled,
            checked = checked,
            interactionSource = interactionSource,
            thumbContent = {
                if (checked) {
                    Icon(
                        imageVector = Icons.TwoTone.Check,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.primary,
                        modifier = Modifier.size(SwitchDefaults.IconSize),
                    )
                } else {
                    Icon(
                        imageVector = Icons.TwoTone.Close,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.surfaceBright,
                        modifier = Modifier.size(SwitchDefaults.IconSize),
                    )
                }
            },
            onCheckedChange = null,
        )
    }
}

@Composable
fun SettingsJumpPageWidget(
    icon: ImageVector? = null,
    title: String,
    description: String? = null,
    enabled: Boolean = true,
    selected: Boolean = false,
    trailingIcon: ImageVector = Icons.TwoTone.ChevronRight,
    onClick: () -> Unit,
) {
    SettingsBaseWidget(
        icon = icon,
        title = title,
        description = description,
        enabled = enabled,
        selected = selected,
        onClick = onClick,
    ) {
        Icon(
            imageVector = trailingIcon,
            contentDescription = null,
            tint = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.size(22.dp),
        )
    }
}
