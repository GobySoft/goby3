# Build targets:
#   base (amd64): docker build -f .circleci/docker/noble/Dockerfile --build-arg TARGET_ARCH=amd64 -t gobysoft/goby3-ubuntu-build-base:24.04.N .
#   arm64:        docker build -f .circleci/docker/noble/Dockerfile --build-arg TARGET_ARCH=arm64 -t gobysoft/goby3-ubuntu-build-arm64:24.04.N .
#   armhf:        docker build -f .circleci/docker/noble/Dockerfile --build-arg TARGET_ARCH=armhf -t gobysoft/goby3-ubuntu-build-armhf:24.04.N .
FROM gobysoft/ubuntu-build-base:24.04.1

ARG TARGET_ARCH=amd64

WORKDIR /root

SHELL ["/bin/bash", "-c"]

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get -y install dirmngr wget curl gnupg && \
    export GOBYSOFT_SIGNING_KEY=19478082E2F8D3FE && \
    install -d -m 0755 /etc/apt/keyrings && \
    gpg --keyserver keyserver.ubuntu.com --recv-keys ${GOBYSOFT_SIGNING_KEY} && gpg --export ${GOBYSOFT_SIGNING_KEY} >/etc/apt/keyrings/gobysoft.gpg && \
    echo "deb [signed-by=/etc/apt/keyrings/gobysoft.gpg] http://packages.gobysoft.org/$(. /etc/os-release; echo "$ID")/release/ $(. /etc/os-release; echo "$VERSION_CODENAME")/" >/etc/apt/sources.list.d/gobysoft_release.list

# Eclipse publishes Zenoh rather than the distributions: one flat repository for every release
RUN curl -fsSL https://download.eclipse.org/zenoh/debian-repo/zenoh-public-key | gpg --dearmor -o /etc/apt/keyrings/zenoh.gpg && \
    echo "deb [signed-by=/etc/apt/keyrings/zenoh.gpg] https://download.eclipse.org/zenoh/debian-repo/ /" >/etc/apt/sources.list.d/eclipse_zenoh.list

# Clone the Debian packaging project and install the dependencies it declares
RUN git clone \
    https://github.com/GobySoft/goby-debian -b 3.0 debian

# a cross build of noble's libwt4-dev breaks mk-build-deps unless it is installed first
RUN if [ "${TARGET_ARCH}" != amd64 ]; then \
      apt-get update && apt-get -y install libwt4-dev:${TARGET_ARCH}; \
    fi

RUN apt-get update && \
    case "${TARGET_ARCH}" in \
      amd64) \
        mk-build-deps -t "apt-get -y --no-install-recommends -o Debug::pkgProblemResolver=yes" -i "debian/control" ;; \
      arm64|armhf) \
        mk-build-deps --build-dep -a "${TARGET_ARCH}" --host-arch "${TARGET_ARCH}" --build-arch amd64 -t "apt-get -y --no-install-recommends -o Debug::pkgProblemResolver=yes" -i "debian/control" ;; \
      *) \
        echo "Unsupported TARGET_ARCH: ${TARGET_ARCH}. Expected one of: amd64, arm64, armhf." >&2; \
        exit 1 ;; \
    esac && \
    apt-get -y install ccache libdccl5-dev:${TARGET_ARCH} libdccl5:${TARGET_ARCH} dccl5-compiler && \
    rm -rf /var/lib/apt/lists/*
