package com.hexadecinull.vineos.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.Button
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.data.models.AppSettings
import com.hexadecinull.vineos.ui.onboarding.AgreementPage
import com.hexadecinull.vineos.ui.onboarding.CheckPage
import com.hexadecinull.vineos.ui.onboarding.ONBOARDING_CURRENT_VERSION
import com.hexadecinull.vineos.ui.onboarding.StylePage
import com.hexadecinull.vineos.ui.onboarding.WaysPage
import com.hexadecinull.vineos.ui.onboarding.WelcomePage
import com.hexadecinull.vineos.ui.theme.rememberMotion

private const val PAGE_AGREEMENT = 3
private const val PAGE_COUNT = 5
private const val CONTENT_MAX_WIDTH_DP = 600

/** First start flow in five short pages. The agreement page cannot be skipped. */
@Composable
fun OnboardingScreen(
    settings: AppSettings,
    update: SettingsUpdate,
    onOpenAgreement: () -> Unit,
    onOpenPrivacy: () -> Unit,
    onFinished: () -> Unit,
    modifier: Modifier = Modifier,
) {
    var page by rememberSaveable { mutableIntStateOf(0) }
    var accepted by rememberSaveable { mutableStateOf(false) }
    val motion = rememberMotion()
    val progress by animateFloatAsState((page + 1f) / PAGE_COUNT, motion.tweenSpec(250), label = "onboardingProgress")
    val last = page == PAGE_COUNT - 1

    BackHandler(enabled = page > 0) { page -= 1 }

    Surface(modifier = modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
        Box(Modifier.fillMaxSize().statusBarsPadding().navigationBarsPadding(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.fillMaxHeight().widthIn(max = CONTENT_MAX_WIDTH_DP.dp)) {
                Row(
                    Modifier
                        .fillMaxWidth()
                        .padding(start = 24.dp, end = 12.dp, top = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        stringResource(R.string.onboarding_step, page + 1, PAGE_COUNT),
                        style = MaterialTheme.typography.labelLarge,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.weight(1f),
                    )
                    if (page < PAGE_AGREEMENT) {
                        TextButton(onClick = { page = PAGE_AGREEMENT }) { Text(stringResource(R.string.onboarding_skip)) }
                    } else {
                        Spacer(Modifier.height(40.dp))
                    }
                }
                LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth().padding(horizontal = 24.dp))
                AnimatedContent(
                    targetState = page,
                    modifier = Modifier.weight(1f).fillMaxWidth(),
                    transitionSpec = {
                        if (!motion.enabled) {
                            EnterTransition.None togetherWith ExitTransition.None
                        } else {
                            val direction = if (targetState > initialState) 1 else -1
                            (fadeIn(tween(180)) + slideInHorizontally(tween(180)) { full -> direction * full / 8 }) togetherWith
                                fadeOut(tween(120))
                        }
                    },
                    label = "onboardingPage",
                ) { target ->
                    when (target) {
                        0 -> WelcomePage()
                        1 -> WaysPage()
                        2 -> StylePage(settings, update)
                        PAGE_AGREEMENT -> AgreementPage(accepted, { accepted = it }, onOpenAgreement, onOpenPrivacy)
                        else -> CheckPage()
                    }
                }
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 24.dp, vertical = 16.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    if (page > 0) {
                        TextButton(onClick = { page -= 1 }) { Text(stringResource(R.string.action_back)) }
                    }
                    Spacer(Modifier.weight(1f))
                    Button(
                        enabled = page != PAGE_AGREEMENT || accepted,
                        onClick = {
                            if (last) {
                                update { it.copy(onboardingDone = true, onboardingVersion = ONBOARDING_CURRENT_VERSION) }
                                onFinished()
                            } else {
                                page += 1
                            }
                        },
                    ) {
                        Text(stringResource(if (last) R.string.onboarding_finish else R.string.action_next))
                    }
                }
            }
        }
    }
}
