package com.hexadecinull.vineos.engine

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class UserlandStateTest {
    companion object {
        const val PASSING = "vu_probe=1\narch=x86_64\nkernel=6.18.44-fc-v1782\npage_size=4096\nuid=0\nseccomp_mode=0\nseccomp_filters=0\n" +
            "seccomp_trap=1\nsyscall_user_dispatch=1\nmemfd_create=1\npidfd_open=1\nprocess_vm_readv=1\npage_size_4k=1\n" +
            "gate_install=ok\ncheck.getpid=ok\ncheck.getuid_raw=ok\ncheck.virtual_file=ok\ncheck.virtual_missing=ok\n" +
            "check.pipe_passthrough=ok\ncheck.fork_inherits=ok\ncheck.sigmask=ok\ncheck.thread=ok\n" +
            "check.signal_raw=ok\ncheck.signal_raise=ok\n" +
            "check.thread_stress=ok\nemulated_call_ns=917\ntrapped=3025\nhandled=4\npassthrough=3021\ncheck.trapped=ok\nresult=pass\n"
    }

    private fun caps(state: UserlandState) = (state as UserlandState.Done).caps

    @Test
    fun `a full passing run is parsed`() {
        val state = UserlandProbeParse.parse(PASSING, 0)
        assertThat(state.passed).isTrue()
        val c = caps(state)
        assertThat(c.arch).isEqualTo("x86_64")
        assertThat(c.pageSize).isEqualTo(4096)
        assertThat(c.seccompMode).isEqualTo(0)
        assertThat(c.seccompTrap).isTrue()
        assertThat(c.syscallUserDispatch).isTrue()
        assertThat(c.checks.size).isEqualTo(12)
        assertThat(c.emulatedCallNs).isEqualTo(917L)
        assertThat(c.summary()).contains("12 checks passed")
        assertThat(c.summary()).contains("917 ns")
    }

    @Test
    fun `a failing check is named in the summary`() {
        val state = UserlandProbeParse.parse(
            PASSING.replace("check.thread=ok", "check.thread=fail:signal11").replace("result=pass", "result=fail"),
            1
        )
        assertThat(state.passed).isFalse()
        assertThat(caps(state).summary()).isEqualTo("failed: thread (fail:signal11)")
    }

    @Test
    fun `a refused gate is reported with its step`() {
        val text = "vu_probe=1\narch=aarch64\nseccomp_trap=1\ngate_install=seccomp\ngate_errno=1\nresult=fail\n"
        val state = UserlandProbeParse.parse(text, 2)
        assertThat(state.passed).isFalse()
        assertThat(caps(state).summary()).isEqualTo("the kernel refused the gate (seccomp)")
    }

    @Test
    fun `output without the marker is a failure with the exit meaning`() {
        val killed = UserlandProbeParse.parse("", 159) as UserlandState.Failed
        assertThat(killed.reason).contains("SIGSYS")
        val other = UserlandProbeParse.parse("garbage\n", 139) as UserlandState.Failed
        assertThat(other.reason).contains("signal 11")
        val timeout = UserlandProbeParse.parse("", null) as UserlandState.Failed
        assertThat(timeout.reason).contains("did not finish in time")
    }

    @Test
    fun `a probe that dies halfway does not pass`() {
        val state = UserlandProbeParse.parse("vu_probe=1\narch=aarch64\ngate_install=ok\ncheck.getpid=ok\n", 159)
        assertThat(state.passed).isFalse()
        assertThat(caps(state).summary()).contains("did not finish")
    }

    @Test
    fun `a saved result round trips with its exit code`() {
        val saved = UserlandProbeParse.serialize(PASSING, 0)
        val back = UserlandProbeParse.parseSaved(saved)!!
        assertThat(back.passed).isTrue()
        assertThat(caps(back).exitCode).isEqualTo(0)
        assertThat(UserlandProbeParse.parseSaved("not saved")).isNull()
        val timedOut = UserlandProbeParse.parseSaved(UserlandProbeParse.serialize("vu_probe=1\n", null))!!
        assertThat(caps(timedOut).exitCode).isNull()
    }

    @Test
    fun `oversized output is cut and odd lines are ignored`() {
        val big = "vu_probe=1\n" + "x".repeat(20000) + "\n=novalue\nresult=pass\n"
        val state = UserlandProbeParse.parse(big, 0)
        assertThat(caps(state).raw.length <= 8000).isTrue()
        assertThat(state.passed).isFalse()
    }
}
