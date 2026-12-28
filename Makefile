CXX ?= c++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Werror
RKLLM_INCLUDE ?=
CPPFLAGS += -I. $(if $(RKLLM_INCLUDE),-I$(RKLLM_INCLUDE),)
LDLIBS += -l:librkllmrt.so -lpthread -lcrypto

CORE = config.cpp http.cpp json.cpp chat.cpp engine.cpp
HEADERS = config.hpp http.hpp json.hpp chat.hpp engine.hpp

all: rkrobot-llm rkrobot-llm-demo

rkrobot-llm-demo: demo-main.cpp demo.cpp config.cpp json.cpp config.hpp json.hpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) demo-main.cpp demo.cpp config.cpp json.cpp -lcrypto -o $@

rkrobot-llm: service.cpp $(CORE) $(HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) service.cpp $(CORE) $(LDLIBS) -o $@

# Keep host tests independent of the target compiler and linker flags.
BUILD_CXX ?= $(CXX)
BUILD_FLAGS = -std=c++17 -Wall -Wextra -Werror -I.

test-contract: tests/test-contract.cpp json.cpp chat.cpp config.cpp http.cpp http.hpp json.hpp chat.hpp config.hpp
	$(BUILD_CXX) $(BUILD_FLAGS) $(filter %.cpp,$^) -lcrypto -o $@

test-demo-build: tests/test-demo.cpp demo.cpp http.cpp json.cpp config.cpp http.hpp json.hpp config.hpp
	$(BUILD_CXX) $(BUILD_FLAGS) $(filter %.cpp,$^) -lcrypto -pthread -o $@

check: test-contract test-demo-build
	./test-contract
	./test-demo-build

install: all
	install -d $(DESTDIR)/usr/lib/systemd/system-preset
	install -m 0644 20-rkrobot-llm.preset $(DESTDIR)/usr/lib/systemd/system-preset/
	install -d $(DESTDIR)/opt/rkrobot-llm/bin $(DESTDIR)/usr/lib/systemd/system $(DESTDIR)/usr/share/doc/rkrobot-llm $(DESTDIR)/etc/rkrobot-llm
	install -m 0755 rkrobot-llm-demo $(DESTDIR)/opt/rkrobot-llm/bin/
	install -m 0755 rkrobot-llm $(DESTDIR)/opt/rkrobot-llm/bin/
	install -m 0644 rkrobot-llm.service $(DESTDIR)/usr/lib/systemd/system/
	install -m 0644 README.md $(DESTDIR)/usr/share/doc/rkrobot-llm/
	install -m 0644 config.yaml $(DESTDIR)/etc/rkrobot-llm/config.yaml

.PHONY: all check install
