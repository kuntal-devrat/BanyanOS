#!/system/bin/sh
# Chooses the hwui renderer from ro.boot.vine.gpu and applies the performance profile, Vulkan needs Android 10 or newer.
backend="$(getprop ro.boot.vine.gpu)"
perf="$(getprop ro.boot.vine.perf)"
sdk="$(getprop ro.build.version.sdk)"

case "$backend" in
    vulkan)
        if [ "${sdk:-0}" -ge 29 ]; then
            setprop debug.hwui.renderer skiavk
        else
            log -t vine-gpu "Vulkan needs Android 10 or newer, using OpenGL ES"
            setprop debug.hwui.renderer opengl
        fi
        ;;
    gles)
        if [ "${sdk:-0}" -ge 29 ]; then
            setprop debug.hwui.renderer skiagl
        else
            setprop debug.hwui.renderer opengl
        fi
        ;;
    software)
        setprop debug.sf.hw 0
        setprop debug.egl.hw 0
        ;;
esac

case "$perf" in
    performance) setprop debug.sf.disable_backpressure 1 ;;
    battery) setprop debug.sf.latch_unsignaled 0 ;;
esac

log -t vine-gpu "backend=${backend:-auto} perf=${perf:-balanced}"
