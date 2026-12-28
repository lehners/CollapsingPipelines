#!/bin/bash
set -euo pipefail
IMAGE=umbra-docker-7be3269b0.tar.gz

echo "Downloading Docker image..."
wget "https://db.in.tum.de/~lehner/$IMAGE" -O "$IMAGE"

echo "Loading Docker image..."
docker load -i "$IMAGE"
rm "$IMAGE"   # Docker keeps its own copy

echo "Done!"
