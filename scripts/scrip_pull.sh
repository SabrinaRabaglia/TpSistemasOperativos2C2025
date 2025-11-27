#!/bin/bash

# Function to build a module
build_module() {
    module_name=$1
    echo "Building $module_name..."
    if (cd "$module_name" && make); then
        echo "$module_name built successfully."
    else
        echo "Error building $module_name. Aborting."
        exit 1
    fi
}

# Number of workers to start, defaults to 1 if not provided
NUM_WORKERS=${1:-1}
# The query file path is relative to the root of the project
QUERY_FILE=${2:-"query_control/src/queries/crear_materias.query"}
QUERY_PRIORITY=${3:-"ALTA"}

# Build all modules
build_module "master"
build_module "storage"
build_module "worker"
build_module "query_control"

echo "All modules built."

# Create a temporary directory for logs
LOG_DIR="logs"
mkdir -p "$LOG_DIR"
echo "Logs will be stored in '$LOG_DIR' directory."

# Run Storage in the background
echo "Starting Storage..."
(cd storage && ./bin/storage storage.config > "../$LOG_DIR/storage.log" 2>&1 &)
STORAGE_PID=$!
echo "Storage started with PID $STORAGE_PID"
sleep 1 # Give it a moment to initialize

# Run Master in the background
echo "Starting Master..."
(cd master && ./bin/master master.config > "../$LOG_DIR/master.log" 2>&1 &)
MASTER_PID=$!
echo "Master started with PID $MASTER_PID"
sleep 1 # Give it a moment to initialize

# Run Workers in the background
WORKER_PIDS=()
for (( i=1; i<=NUM_WORKERS; i++ ))
do
    echo "Starting Worker $i..."
    (cd worker && ./bin/worker worker.config "$i" > "../$LOG_DIR/worker_$i.log" 2>&1 &)
    WORKER_PID=$!
    WORKER_PIDS+=($WORKER_PID)
    echo "Worker $i started with PID $WORKER_PID"
done

# Give workers a moment to connect
sleep 1

# Run Query Control in the foreground
echo "Starting Query Control..."
echo "Using query file: '$QUERY_FILE' with priority: '$QUERY_PRIORITY'"
# The QUERY_FILE path is relative to the project root.
# We need to adjust it to be relative to the 'query_control' directory.
QUERY_FILE_RELATIVE_PATH="${QUERY_FILE#query_control/}"
(cd query_control && ./bin/query_control queryControl.config "$QUERY_FILE_RELATIVE_PATH" "$QUERY_PRIORITY" > "../$LOG_DIR/query_control.log" 2>&1)


echo "Query Control finished."
echo "Killing all background processes..."

# Kill all background processes when query_control finishes
kill $STORAGE_PID
kill $MASTER_PID
for pid in "${WORKER_PIDS[@]}"; do
    kill "$pid"
done

echo "All processes killed. Check logs in '$LOG_DIR' directory."
