package com.hexadecinull.vineos.util

import com.google.common.truth.Truth.assertThat
import com.hexadecinull.vineos.data.models.GpuBackend
import org.junit.Test

class GpuSupportTest {
    @Test
    fun `a good probe line is parsed`() {
        val probe = GpuSupport.parseVulkanProbe("1|1.3|Adreno (TM) 740|")
        assertThat(probe.usable).isTrue()
        assertThat(probe.version).isEqualTo("1.3")
        assertThat(probe.device).isEqualTo("Adreno (TM) 740")
        assertThat(probe.note).isEmpty()
    }

    @Test
    fun `a failed probe keeps its reason`() {
        val probe = GpuSupport.parseVulkanProbe("0|||libvulkan.so is not available")
        assertThat(probe.usable).isFalse()
        assertThat(probe.note).isEqualTo("libvulkan.so is not available")
    }

    @Test
    fun `a malformed probe line counts as unusable`() {
        assertThat(GpuSupport.parseVulkanProbe("").usable).isFalse()
        assertThat(GpuSupport.parseVulkanProbe("1|1.1").usable).isFalse()
    }

    @Test
    fun `vulkan is only offered when the probe worked`() {
        val without = GpuSupport.Info(vulkan = true, vulkanVersion = "1.1", gles = "3.2", vulkanUsable = false)
        val with = without.copy(vulkanUsable = true)
        assertThat(without.supports(GpuBackend.VULKAN)).isFalse()
        assertThat(without.supports(GpuBackend.GLES)).isTrue()
        assertThat(with.supports(GpuBackend.VULKAN)).isTrue()
    }

    @Test
    fun `the picker never lists vulkan on a device without it`() {
        val none = GpuSupport.Info(vulkan = false, vulkanVersion = "", gles = "3.0")
        val offered = GpuBackend.entries.filter { none.supports(it) }
        assertThat(offered).containsExactly(GpuBackend.AUTO, GpuBackend.GLES, GpuBackend.SOFTWARE).inOrder()
    }

    @Test
    fun `host presenter numbers match the native side`() {
        assertThat(GpuBackend.SOFTWARE.presenter(vulkanUsable = true)).isEqualTo(0)
        assertThat(GpuBackend.GLES.presenter(vulkanUsable = true)).isEqualTo(1)
        assertThat(GpuBackend.VULKAN.presenter(vulkanUsable = false)).isEqualTo(2)
        assertThat(GpuBackend.VULKAN.presenter(vulkanUsable = true)).isEqualTo(2)
    }

    @Test
    fun `automatic takes vulkan only when the probe passed`() {
        assertThat(GpuBackend.AUTO.presenter(vulkanUsable = true)).isEqualTo(GpuBackend.HOST_VULKAN)
        assertThat(GpuBackend.AUTO.presenter(vulkanUsable = false)).isEqualTo(GpuBackend.HOST_GLES)
    }
}
