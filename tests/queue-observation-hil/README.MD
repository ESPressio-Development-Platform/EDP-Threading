# Cross-core task queue observation

This device fixture realizes two ordinary TaskExecutionFacility resources and one DedicatedWorkerLease with the existing ESP-IDF providers. One ordinary facility is unselected; the other two resources select a bounded diagnostic policy. The application publishes on core zero and Workers execute on core one. The fixture checks accepted-by-value identities, a full-queue rejection, abandonment before dispatch, repeated reuse, actual callback start/end, and normal shutdown. The synthetic identities are fixture values.

Build for each board using the GitHub dependencies in platformio.ini:

    pio run -d tests/queue-observation-hil -e esp32dev
    pio run -d tests/queue-observation-hil -e esp32s3

Flash the explicitly selected board and observe a fresh boot at 115200 baud. Require QUEUE_OBSERVATION_PASS and the preceding QUEUE_COST line. QUEUE_COST reports the actual record sizes, total wall time of 64 sequential empty tasks (including polling), and observed queue delay. The elapsed-loop comparison includes native scheduling and is not an isolated observer overhead benchmark.
