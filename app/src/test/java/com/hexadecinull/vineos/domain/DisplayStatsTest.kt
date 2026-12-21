package com.hexadecinull.vineos.domain

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class DisplayStatsTest {
    private fun info(guest: Long, drawn: Long, presenter: Long = 2, width: Long = 720, height: Long = 1280) =
        longArrayOf(1, 1, width, height, guest, drawn, presenter, presenter)

    @Test
    fun `the first sample reports zero rates but the right presenter and size`() {
        val stats = DisplayStatsMeter().update(info(guest = 10, drawn = 10), nowMs = 1_000)!!
        assertThat(stats.drawnFps).isEqualTo(0)
        assertThat(stats.guestFps).isEqualTo(0)
        assertThat(stats.presenter).isEqualTo(Presenter.VULKAN)
        assertThat(stats.width).isEqualTo(720)
        assertThat(stats.height).isEqualTo(1280)
    }

    @Test
    fun `rates are frames over elapsed time`() {
        val meter = DisplayStatsMeter()
        meter.update(info(0, 0), 1_000)
        val stats = meter.update(info(guest = 15, drawn = 30), 1_500)!!
        assertThat(stats.drawnFps).isEqualTo(60)
        assertThat(stats.guestFps).isEqualTo(30)
    }

    @Test
    fun `a counter that went backwards counts as no frames`() {
        val meter = DisplayStatsMeter()
        meter.update(info(100, 100), 1_000)
        val stats = meter.update(info(5, 5), 2_000)!!
        assertThat(stats.drawnFps).isEqualTo(0)
        assertThat(stats.guestFps).isEqualTo(0)
    }

    @Test
    fun `no presenter yet is reported as null`() {
        val stats = DisplayStatsMeter().update(info(0, 0, presenter = -1), 1_000)!!
        assertThat(stats.presenter).isNull()
    }

    @Test
    fun `a short array gives no stats`() {
        assertThat(DisplayStatsMeter().update(longArrayOf(1, 2, 3), 1_000)).isNull()
    }

    @Test
    fun `reset starts the measurement over`() {
        val meter = DisplayStatsMeter()
        meter.update(info(0, 0), 1_000)
        meter.reset()
        val stats = meter.update(info(500, 500), 1_100)!!
        assertThat(stats.drawnFps).isEqualTo(0)
    }

    @Test
    fun `presenter codes match the native side`() {
        assertThat(Presenter.fromCode(0)).isEqualTo(Presenter.SOFTWARE)
        assertThat(Presenter.fromCode(1)).isEqualTo(Presenter.GLES)
        assertThat(Presenter.fromCode(2)).isEqualTo(Presenter.VULKAN)
        assertThat(Presenter.fromCode(7)).isNull()
    }
}
