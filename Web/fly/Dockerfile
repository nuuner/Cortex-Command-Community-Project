FROM joseluisq/static-web-server:2
ENV SERVER_PORT=8080 SERVER_ROOT=/public SERVER_CONFIG_FILE=/sws.toml
# Its own layer, so that an update of the game doesn't upload the sounds again.
COPY sounds /public
COPY sws.toml /sws.toml
COPY game /public
