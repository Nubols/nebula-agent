ARG BASE=ubuntu:22.04@sha256:0a9887931b0e38af2e3487ed39e29436b0535c4f3f52e57745baaf79d1898956
FROM ${BASE} AS build
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get upgrade -y && apt-get install -y --no-install-recommends \
    build-essential make libcurl4-openssl-dev libssl-dev ca-certificates python3 binutils
WORKDIR /src
COPY Makefile VERSION ./
COPY src/ src/
COPY include/ include/
COPY resources/ resources/
COPY docs/ docs/
COPY scripts/ scripts/
COPY tests/ tests/
COPY mk/ mk/
COPY profiling/ profiling/
ARG BASE
ARG REVISION
ARG DIRTY
ENV NEBULA_SOURCE_REVISION=${REVISION} NEBULA_SOURCE_DIRTY=${DIRTY} NEBULA_BUILD_BASE_IMAGE=${BASE}
RUN make -j2 nebula \
    CXXFLAGS='-std=c++17 -Wall -Wextra -Werror -Iinclude -MMD -MP -O2 -march=x86-64 -mtune=generic' \
    CFLAGS='-Iinclude -O2 -march=x86-64 -mtune=generic'
RUN mkdir /out && cp nebula /out/nebula && \
    python3 tests/compatibility/artifact.py nebula /out/manifest.json && \
    dpkg-query -W > /out/build-packages.txt
FROM build AS upgrade-fixture
# Test-only second version: never a historical release or a publication candidate.
RUN printf '0.0.0-fixture\n' > VERSION && NEBULA_SOURCE_DIRTY=true make -j2 nebula \
    CXXFLAGS='-std=c++17 -Wall -Wextra -Werror -Iinclude -MMD -MP -O2 -march=x86-64 -mtune=generic' \
    CFLAGS='-Iinclude -O2 -march=x86-64 -mtune=generic' && \
    cp nebula /out/nebula && NEBULA_SOURCE_DIRTY=true python3 tests/compatibility/artifact.py nebula /out/manifest.json
FROM scratch AS artifact
COPY --from=build /out/ /

FROM scratch AS fixture-artifact
COPY --from=upgrade-fixture /out/ /
