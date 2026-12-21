package com.hexadecinull.vineos.di

import dagger.Module
import dagger.Provides
import dagger.hilt.InstallIn
import dagger.hilt.components.SingletonComponent
import java.util.concurrent.TimeUnit
import javax.inject.Singleton
import okhttp3.OkHttpClient

/** Hilt bindings for networking. ROM files are verified by SHA-256, not pinned, because SourceForge serves them from many mirrors. */
@Module
@InstallIn(SingletonComponent::class)
object NetworkModule {

    /** One shared client, so connection pools and caches are reused by every download. */
    @Provides
    @Singleton
    fun provideOkHttpClient(): OkHttpClient = OkHttpClient.Builder()
        .connectTimeout(30, TimeUnit.SECONDS)
        .readTimeout(60, TimeUnit.SECONDS)
        .writeTimeout(30, TimeUnit.SECONDS)
        .followRedirects(true)
        .followSslRedirects(true)
        .build()
}
