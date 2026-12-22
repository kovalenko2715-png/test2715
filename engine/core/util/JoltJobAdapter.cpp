// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "JoltJobAdapter.h"

#ifdef JASPERENGINE_PHYSICS_3D

#include "jobs/JobSystem.h"

#include <chrono>
#include <thread>

using namespace jasperengine;

JoltJobAdapter::JoltJobAdapter(JPH::uint maxJobs, JPH::uint maxBarriers): JPH::JobSystemWithBarrier(maxBarriers){
    jobPool.Init(maxJobs, maxJobs);
}

JoltJobAdapter::~JoltJobAdapter(){
    // a barrier's waiter may have run a job before its envelope reached a worker: the
    // envelope still holds the job's last reference, and its Release() calls FreeJob here
    envelopes.wait();
}

bool JoltJobAdapter::waitForQueued(double timeoutSeconds){
    // the workers run them, visits and all: a wait that helped would leave the visits queued
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (!envelopes.isZero()){
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

int JoltJobAdapter::GetMaxConcurrency() const{
    // the workers and the thread that steps the world
    return jobs::system().getWorkerCount() + 1;
}

JPH::JobSystem::JobHandle JoltJobAdapter::CreateJob(const char* name, JPH::ColorArg color, const JobFunction& function, JPH::uint32 numDependencies){
    JPH::uint32 index;
    for (;;){
        index = jobPool.ConstructObject(name, color, this, function, numDependencies);
        if (index != AvailableJobs::cInvalidObjectIndex)
            break;
        // every job slot is taken: the ones running free theirs
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    Job* job = &jobPool.Get(index);
    // the handle keeps a reference: the job is queued below and may complete at once
    JobHandle handle(job);
    if (numDependencies == 0)
        QueueJob(job);
    return handle;
}

void JoltJobAdapter::QueueJob(Job* job){
    jobs::JobSystem& system = jobs::system();
    if (system.isSingleThreaded()){
        job->Execute();
        return;
    }
    // the envelope keeps the job alive until it ran; a barrier waiter may run it first
    // (Execute runs a job once). Counted: the adapter outlives every envelope
    job->AddRef();
    envelopes.run([job](){
        job->Execute();
        job->Release();
    }, jobs::Lane::High, "jolt");
}

void JoltJobAdapter::QueueJobs(Job** list, JPH::uint count){
    for (JPH::uint i = 0; i < count; i++)
        QueueJob(list[i]);
}

void JoltJobAdapter::FreeJob(Job* job){
    jobPool.DestructObject(job);
}

#endif // JASPERENGINE_PHYSICS_3D
