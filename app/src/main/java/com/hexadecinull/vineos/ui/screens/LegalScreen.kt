package com.hexadecinull.vineos.ui.screens

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.ui.components.MarkdownView
import com.hexadecinull.vineos.ui.components.VineScaffold

enum class LegalDoc(val asset: String, val titleRes: Int) {
    AGREEMENT("user_agreement.md", R.string.legal_agreement),
    PRIVACY("privacy_policy.md", R.string.legal_privacy),
    ;

    companion object {
        fun fromName(name: String?): LegalDoc = entries.firstOrNull { it.name == name } ?: AGREEMENT
    }
}

/** Shows the user agreement or the privacy policy from the bundled Markdown. */
@Composable
fun LegalScreen(doc: LegalDoc, onBack: () -> Unit, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val text = remember(doc) {
        runCatching { context.assets.open("legal/" + doc.asset).bufferedReader().use { it.readText() } }.getOrDefault("")
    }
    VineScaffold(title = stringResource(doc.titleRes), onBack = onBack, modifier = modifier) { padding ->
        Column(
            modifier = Modifier
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp)
                .padding(bottom = 32.dp),
        ) {
            MarkdownView(text)
        }
    }
}
