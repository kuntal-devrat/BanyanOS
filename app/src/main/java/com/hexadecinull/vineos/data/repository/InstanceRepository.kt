package com.hexadecinull.vineos.data.repository

import com.hexadecinull.vineos.data.models.InstanceSettings
import com.hexadecinull.vineos.data.models.VMInstance
import com.hexadecinull.vineos.data.models.VMStatus
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.flow.Flow

/** Thin layer over the instance table. The UI and VineVMManager never touch the DAO directly. */
@Singleton
class InstanceRepository @Inject constructor(private val dao: VMInstanceDao) {
    fun observeAll(): Flow<List<VMInstance>> = dao.observeAll()

    suspend fun getById(id: String): VMInstance? = dao.getById(id)

    suspend fun save(instance: VMInstance) = dao.insert(instance)

    suspend fun update(instance: VMInstance) = dao.update(instance)

    suspend fun updateStatus(id: String, status: VMStatus) = dao.updateStatus(id, status)

    suspend fun updateBasics(id: String, name: String, emoji: String, ramMb: Int, cpuCores: Int) =
        dao.updateBasics(id, name, emoji, ramMb, cpuCores)

    suspend fun updateSettings(id: String, settings: InstanceSettings) = dao.updateSettings(id, settings.encode())

    /** Moves the instance to the top of the "recent" ordering. */
    suspend fun touchLastUsed(id: String) = dao.updateLastUsed(id)

    /** Called at startup. Nothing can be running after a process restart, so every instance goes back to stopped. */
    suspend fun resetAllStatuses() = dao.resetAllStatuses()

    suspend fun delete(instance: VMInstance) = dao.delete(instance)

    suspend fun deleteById(id: String) = dao.deleteById(id)
}
