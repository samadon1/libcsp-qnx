# QNX reuses the POSIX queue, semaphore, clock and time code unchanged.
# Only the system hooks differ.
target_sources(csp PRIVATE
  ../posix/csp_clock.c
  ../posix/csp_queue.c
  ../posix/csp_semaphore.c
  ../posix/csp_time.c
  ../posix/pthread_queue.c
  csp_system.c
  )

find_package(Threads REQUIRED)
target_link_libraries(csp PRIVATE Threads::Threads)
