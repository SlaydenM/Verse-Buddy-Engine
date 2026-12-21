# Verse-Buddy-Engine
Backend audio streaming service

# Dev Info
**Test comms**
- `docker exec -it verse_buddy_engine bash -c "g++ -std=c++17 /app/src/test_sender.cpp -o /tmp/test_sender -lpthread && /tmp/test_sender"`  
- `docker exec -it verse_buddy_engine /tmp/test_sender`

**Recompile + Restart**  
`docker compose exec engine sh -c "rm -f /build/server && cmake --build /build -j" && docker compose restart engine`

**Display logs**  
`docker compose logs -f engine`

**Run Unit Tests (if you add GoogleTest / Catch2 via CTest)**  
`docker compose exec engine ctest --test-dir /build --output-on-failure`

**Run Iterative Compile After File Save**  
- `find /app/src -type f | entr -r sh -c "cmake --build /build -j && /build/server"`
- `find /app/src /app/src/state -type f | entr -r sh -c "cmake --build /build -j && /build/server"`
- `docker compose exec -it engine find /app/src -type f | entr -r sh -c "cmake --build /build -j && /build/server"`

**Kill the server**  
`docker exec -it verse_buddy_engine pkill -f engine_server`