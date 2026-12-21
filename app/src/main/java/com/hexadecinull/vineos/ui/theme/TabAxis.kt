package com.hexadecinull.vineos.ui.theme

object TabAxis {
    val routes: List<String> = listOf("home", "roms", "settings")

    fun index(route: String?): Int = routes.indexOf(route)

    fun isTab(route: String?): Boolean = index(route) >= 0

    fun bothTabs(from: String?, to: String?): Boolean = isTab(from) && isTab(to)

    fun forward(from: String?, to: String?): Boolean = index(to) >= index(from)
}
