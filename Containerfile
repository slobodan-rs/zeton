# Switch 1 (libnx) + Switch 2 (kaiHEN / ounce-devkit) build environment
FROM docker.io/devkitpro/devkita64:latest

RUN dkp-pacman -Syu --noconfirm --needed \
        switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-sdl2_mixer switch-curl switch-glm \
    && dkp-pacman -Scc --noconfirm || true

# ounce-devkit (libounce, ouncevk, libkaihen) from https://github.com/ouncebrew/ounce-devkit
RUN curl -fsSL https://raw.githubusercontent.com/ouncebrew/ounce-devkit/main/install.sh -o /tmp/ounce-install.sh \
    && sh /tmp/ounce-install.sh && rm /tmp/ounce-install.sh

WORKDIR /src
