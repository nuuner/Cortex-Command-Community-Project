FROM rust:1-slim AS build
WORKDIR /src
COPY Cargo.toml Cargo.lock ./
COPY src ./src
RUN cargo build --release --locked

FROM debian:stable-slim
RUN useradd --system --no-create-home lobby
COPY --from=build /src/target/release/lobby_server /usr/local/bin/lobby_server
USER lobby
CMD ["lobby_server"]
