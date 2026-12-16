FROM ubuntu:26.04
ENV container=docker

# See also:
# - https://dev.to/flpslv/running-winehq-inside-a-docker-container-52ej
# - https://gitlab.winehq.org/wine/wine/-/wikis/Debian-Ubuntu

ENV DEBIAN_FRONTEND=noninteractive

RUN \
 apt-get update && apt-get install -qq -y \
  ansible gnupg mingw-w64 ninja-build nsis cmake python3 wget p7zip-full xinit xz-utils xwayland-run gcovr && \
 rm -rf /var/lib/apt/lists/*

COPY ansible/winehq.yml /ansible/
RUN ansible-playbook -c local -i localhost, /ansible/winehq.yml && rm -rf /var/lib/apt/lists/*

# https://stackoverflow.com/questions/28405902/how-to-set-the-locale-inside-a-debian-ubuntu-docker-container
ENV \
  LANG=C.UTF-8 \
  LANGUAGE=C \
  LC_ALL=C.UTF-8

CMD ["/bin/bash"]
