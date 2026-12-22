# WARDEN-FSW development / CI image. Linux is required: seccomp, cgroups v2, multiple users.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build git curl ca-certificates pkg-config \
      clang clang-tidy llvm libclang-rt-18-dev cppcheck lcov gcovr \
      libsodium-dev libseccomp-dev libgtest-dev \
      python3 python3-venv python3-dev \
      openjdk-17-jre-headless procps psmisc time sudo \
    && rm -rf /var/lib/apt/lists/*
# Python environment: F' tooling pinned to the v4.4.x line, plus sim/tool deps.
RUN python3 -m venv /opt/venv
ENV PATH=/opt/venv/bin:$PATH
RUN pip install --no-cache-dir \
      "fprime-tools==4.4.0" "fprime-gds==4.4.1" \
      numpy pyyaml jsonschema pynacl matplotlib pytest psutil
# TLA+ tools (TLC model checker), pinned release.
RUN curl -fsSL -o /opt/tla2tools.jar \
      https://github.com/tlaplus/tlaplus/releases/download/v1.8.0/tla2tools.jar || \
    curl -fsSL -o /opt/tla2tools.jar \
      https://github.com/tlaplus/tlaplus/releases/download/v1.7.4/tla2tools.jar
# Unprivileged identities used by the runtime (one Linux user per process role).
RUN for u in w_core w_payload w_guard w_safe w_recovery w_sim w_ground; do useradd -r -M -s /usr/sbin/nologin $u; done \
 && groupadd -r w_sensors && groupadd -r w_act && groupadd -r w_apps \
 && usermod -aG w_sensors w_core && usermod -aG w_sensors w_payload \
 && usermod -aG w_sensors w_guard && usermod -aG w_sensors w_safe \
 && usermod -aG w_apps w_core && usermod -aG w_apps w_payload \
 && usermod -aG w_act w_guard
WORKDIR /warden
