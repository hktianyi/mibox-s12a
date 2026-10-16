CC ?= arm-linux-gnueabihf-gcc
CFLAGS ?= -O2 -Wall
TARGET = bridge
SHIM = libdirac_fix.so

all: $(TARGET) $(SHIM)

$(TARGET): bridge.c
	$(CC) -static $(CFLAGS) bridge.c -o $(TARGET) -lpthread

$(SHIM): libdirac_fix.c
	$(CC) -shared -fPIC -O2 libdirac_fix.c -o $(SHIM)

clean:
	rm -f $(TARGET) $(SHIM)

deploy: $(TARGET) $(SHIM)
	@echo "Stopping service on soundbox..."
	@ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@$${SOUNDBOX_IP:-192.168.123.76} "/data/gemini/service.sh stop" || true
	@echo "Deploying binaries and configs..."
	@scp -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa $(TARGET) $(SHIM) service.sh client.conf root@$${SOUNDBOX_IP:-192.168.123.76}:/data/gemini/
	@ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@$${SOUNDBOX_IP:-192.168.123.76} "chmod +x /data/gemini/bridge /data/gemini/service.sh && /data/gemini/service.sh start"
	@echo "Deployment complete."

.PHONY: all clean deploy
