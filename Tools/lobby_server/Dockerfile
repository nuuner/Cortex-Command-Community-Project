FROM rust:1-slim AS build
WORKDIR /src
COPY Cargo.toml Cargo.lock ./
COPY src ./src
RUN cargo build --release --locked

FROM debian:stable-slim
RUN apt-get update && apt-get install -y --no-install-recommends curl openssl ca-certificates \
    && rm -rf /var/lib/apt/lists/*
RUN useradd --system --no-create-home lobby && mkdir -p /data/stats && chown lobby /data/stats
COPY --from=build /src/target/release/lobby_server /usr/local/bin/lobby_server
COPY upload_stats.sh entrypoint.sh /usr/local/bin/
USER lobby
CMD ["entrypoint.sh"]
