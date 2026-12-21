package com.hexadecinull.vineos.util

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context

/** Copies text to the clipboard. Very long text (a full log) is cut, because a huge clip can fail the clipboard transaction. */
fun copyToClipboard(context: Context, label: String, text: String) {
    val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
    clipboard.setPrimaryClip(ClipData.newPlainText(label, text.take(MAX_CLIP_CHARS)))
}

private const val MAX_CLIP_CHARS = 200_000
