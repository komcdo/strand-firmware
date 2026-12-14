# Builds the controller firmware on any machine (the ESP8266 compiler has no Apple Silicon build).
FROM python:3.12-slim
RUN apt-get update && apt-get install -y --no-install-recommends git nodejs npm && rm -rf /var/lib/apt/lists/*
RUN pip install --no-cache-dir platformio==6.2.0
ENV PLATFORMIO_CORE_DIR=/pio
WORKDIR /work/wled
