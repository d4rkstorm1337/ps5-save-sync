FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential clang lld llvm python3 ca-certificates git curl xz-utils make && \
    rm -rf /var/lib/apt/lists/*
ARG PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
ENV PS5_PAYLOAD_SDK=${PS5_PAYLOAD_SDK}
RUN if [ ! -d "${PS5_PAYLOAD_SDK}" ]; then \
      mkdir -p /tmp/sdk && cd /tmp/sdk && \
      curl -L -o sdk.zip https://github.com/ps5-payload-dev/sdk/releases/latest/download/ps5-payload-sdk.zip && \
      unzip -q sdk.zip && mv ps5-payload-sdk "${PS5_PAYLOAD_SDK}" && rm -rf /tmp/sdk; \
    fi
WORKDIR /work
CMD ["make", "ps5"]
