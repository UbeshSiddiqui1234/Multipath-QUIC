CXX      = g++
CXXFLAGS = -std=c++17 -O2 -pthread -Wall -Wextra

all: client server

client: client.cpp
	$(CXX) $(CXXFLAGS) -o client client.cpp
	@echo "✓ client built"

server: server.cpp
	$(CXX) $(CXXFLAGS) -o server server.cpp
	@echo "✓ server built"

clean:
	rm -f client server received_file.dat metrics.csv

.PHONY: all clean
