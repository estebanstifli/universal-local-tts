# An Ubuntu 24.04 with what the Linux side of the project needs to be built and tried without a
# desktop: Qt 6 for the reader, Speech Dispatcher and its tools, an X server that draws nowhere
# (Xvfb) with a window manager, and PulseAudio with a sink that plays nowhere.
#
#   docker build -t utts-linux-test -f scripts/docker/linux-test.Dockerfile scripts/docker
#   sh scripts/docker/run-linux-tests.sh
#
# (stalonetray gives the virtual desktop a notification area; libvulkan-dev, spirv-headers and
# glslc are what the engine's Vulkan backend is compiled with. There is no graphics card in the
# container: the backend is built and packaged, and the engine is seen to work without loading
# it.)
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config git ca-certificates python3 curl libcurl4 \
        qt6-base-dev libqt6sql6-sqlite libx11-dev libxcb1-dev libxcb-keysyms1-dev libxcb-xtest0-dev \
        xvfb xauth openbox stalonetray xdotool xclip wl-clipboard dbus dbus-x11 \
        speech-dispatcher libspeechd2 pulseaudio pulseaudio-utils alsa-utils libasound2-plugins sox \
        dpkg-dev fakeroot lintian file desktop-file-utils \
        libvulkan-dev spirv-headers glslc \
    && rm -rf /var/lib/apt/lists/*
# The tests run as an ordinary user: Speech Dispatcher and PulseAudio are per-user services.
RUN useradd -m -s /bin/bash tester
USER tester
WORKDIR /home/tester
# The build volume is mounted here; made now so that it belongs to this user.
RUN mkdir -p /home/tester/work
