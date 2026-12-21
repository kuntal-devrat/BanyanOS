package com.hexadecinull.vineos.ui.theme

import androidx.compose.animation.AnimatedContentTransitionScope
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.Easing
import androidx.compose.animation.core.FiniteAnimationSpec
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.graphicsLayer
import androidx.navigation.NavBackStackEntry
import com.hexadecinull.vineos.data.models.AnimationLevel
import kotlinx.coroutines.delay

val Emphasized = CubicBezierEasing(0.2f, 0f, 0f, 1f)
val EmphasizedAccelerate = CubicBezierEasing(0.3f, 0f, 0.8f, 0.15f)
val StandardEasing = CubicBezierEasing(0.2f, 0f, 0f, 1f)

val LocalAnimationLevel = compositionLocalOf { AnimationLevel.FULL }

/** Makes the chosen animation level available to everything below. */
@Composable
fun ProvideAnimationLevel(level: AnimationLevel, content: @Composable () -> Unit) {
    CompositionLocalProvider(LocalAnimationLevel provides level, content = content)
}

/** Durations and transitions scaled by the animation level, scale 0 makes every transition instant. */
class Motion(val scale: Float) {
    val enabled: Boolean get() = scale > 0f

    /** Scales a base duration. */
    fun ms(base: Int): Int = (base * scale).toInt()

    /** A tween with the scaled duration. Snaps when animations are off. */
    fun <T> tweenSpec(durationMs: Int = 300, delayMs: Int = 0, easing: Easing = Emphasized): FiniteAnimationSpec<T> =
        if (!enabled) snap() else tween(ms(durationMs), ms(delayMs), easing)

    fun <T> springSpec(
        damping: Float = Spring.DampingRatioMediumBouncy,
        stiffness: Float = Spring.StiffnessMediumLow,
    ): FiniteAnimationSpec<T> = if (!enabled) snap() else spring(damping, stiffness)

    /** Default appear transition for content. */
    fun enter(): EnterTransition =
        if (!enabled) EnterTransition.None else fadeIn(tween(ms(260), ms(90), Emphasized)) + scaleIn(tween(ms(380), 0, Emphasized), 0.94f)

    /** Default disappear transition for content. */
    fun exit(): ExitTransition = if (!enabled) ExitTransition.None else fadeOut(tween(ms(110), 0, EmphasizedAccelerate))

    /** Switching tabs: the new tab slides a short way in from the side it sits on while the old one slides out the other way. */
    fun tabEnter(forward: Boolean): EnterTransition {
        if (!enabled) return EnterTransition.None
        return slideInHorizontally(tween(ms(360), 0, Emphasized)) { if (forward) it / TAB_SHIFT else -it / TAB_SHIFT } +
            fadeIn(tween(ms(240), ms(90), Emphasized))
    }

    fun tabExit(forward: Boolean): ExitTransition {
        if (!enabled) return ExitTransition.None
        return slideOutHorizontally(tween(ms(300), 0, EmphasizedAccelerate)) { if (forward) -it / TAB_SHIFT else it / TAB_SHIFT } +
            fadeOut(tween(ms(140), 0, EmphasizedAccelerate))
    }

    /** Entering a deeper screen: slides in from the right while fading in. */
    fun pushEnter(): EnterTransition {
        if (!enabled) return EnterTransition.None
        return slideInHorizontally(tween(ms(380), 0, Emphasized)) { it / PUSH_SHIFT } +
            fadeIn(tween(ms(240), ms(80), Emphasized))
    }

    /** The screen underneath a pushed one drifts a little to the left while it fades. */
    fun pushExit(): ExitTransition {
        if (!enabled) return ExitTransition.None
        return slideOutHorizontally(tween(ms(380), 0, Emphasized)) { -it / UNDERLAY_SHIFT } +
            fadeOut(tween(ms(160), 0, EmphasizedAccelerate))
    }

    /** Coming back: the screen underneath returns from the left, the mirror image of [pushExit]. */
    fun popEnter(): EnterTransition {
        if (!enabled) return EnterTransition.None
        return slideInHorizontally(tween(ms(380), 0, Emphasized)) { -it / UNDERLAY_SHIFT } +
            fadeIn(tween(ms(240), ms(80), Emphasized))
    }

    /** The screen being closed leaves the way it came, to the right, the mirror image of [pushEnter]. */
    fun popExit(): ExitTransition {
        if (!enabled) return ExitTransition.None
        return slideOutHorizontally(tween(ms(320), 0, EmphasizedAccelerate)) { it / PUSH_SHIFT } +
            fadeOut(tween(ms(160), 0, EmphasizedAccelerate))
    }

    private companion object {
        const val TAB_SHIFT = 8
        const val PUSH_SHIFT = 4
        const val UNDERLAY_SHIFT = 8
    }
}

/** The Motion for the current animation level. */
@Composable
fun rememberMotion(): Motion {
    val level = LocalAnimationLevel.current
    return remember(level) { Motion(level.scale) }
}

private fun AnimatedContentTransitionScope<NavBackStackEntry>.tabSwitch(): Boolean =
    TabAxis.bothTabs(initialState.destination.route, targetState.destination.route)

private fun AnimatedContentTransitionScope<NavBackStackEntry>.towardsEnd(): Boolean =
    TabAxis.forward(initialState.destination.route, targetState.destination.route)

/** Navigation transition for the screen that opens. */
fun AnimatedContentTransitionScope<NavBackStackEntry>.vineEnter(motion: Motion): EnterTransition =
    if (tabSwitch()) motion.tabEnter(towardsEnd()) else motion.pushEnter()

/** Navigation transition for the screen that is left. */
fun AnimatedContentTransitionScope<NavBackStackEntry>.vineExit(motion: Motion): ExitTransition =
    if (tabSwitch()) motion.tabExit(towardsEnd()) else motion.pushExit()

/** Navigation transition for the screen that comes back into view. */
fun AnimatedContentTransitionScope<NavBackStackEntry>.vinePopEnter(motion: Motion): EnterTransition =
    if (tabSwitch()) motion.tabEnter(towardsEnd()) else motion.popEnter()

/** Navigation transition for the screen that is closed. */
fun AnimatedContentTransitionScope<NavBackStackEntry>.vinePopExit(motion: Motion): ExitTransition =
    if (tabSwitch()) motion.tabExit(towardsEnd()) else motion.popExit()

/** Shrinks the element a little while it is pressed. */
fun Modifier.pressScale(interactionSource: MutableInteractionSource, pressed: Float = 0.97f): Modifier = composed {
    val motion = rememberMotion()
    val isPressed = interactionSource.collectIsPressedAsState().value
    val scale = animateFloatAsState(
        targetValue = if (isPressed && motion.enabled) pressed else 1f,
        animationSpec = spring(Spring.DampingRatioMediumBouncy, Spring.StiffnessMedium),
        label = "pressScale",
    )
    graphicsLayer {
        scaleX = scale.value
        scaleY = scale.value
    }
}

/** Fades list items in one after the other. After [maxSteps] items they appear together, so long lists do not feel slow. */
fun Modifier.staggeredEntrance(index: Int, stepMs: Int = 45, maxSteps: Int = 8): Modifier = composed {
    val motion = rememberMotion()
    val progress = remember { Animatable(if (motion.enabled) 0f else 1f) }
    LaunchedEffect(Unit) {
        if (motion.enabled && progress.value < 1f) {
            delay(motion.ms(index.coerceAtMost(maxSteps) * stepMs).toLong())
            progress.animateTo(1f, motion.tweenSpec(420, 0, Emphasized))
        }
    }
    alpha(progress.value).graphicsLayer {
        translationY = (1f - progress.value) * 36f
    }
}
