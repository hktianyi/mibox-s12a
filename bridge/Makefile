CC = arm-linux-gnueabihf-gcc
CFLAGS ?= -O2 -Wall
GO ?= /usr/local/go/bin/go
TARGET = bridge
DOUBAO_TARGET = doubao_client
SHIM = libdirac_fix.so

all: $(TARGET) $(DOUBAO_TARGET) $(SHIM)

$(TARGET): bridge.c
	$(CC) -static $(CFLAGS) bridge.c -o $(TARGET) -lpthread

$(DOUBAO_TARGET): doubao_client.go go.mod go.sum
	CGO_ENABLED=0 GOOS=linux GOARCH=arm GOARM=7 $(GO) build -ldflags="-s -w" -o $(DOUBAO_TARGET) doubao_client.go

$(SHIM): libdirac_fix.c
	$(CC) -shared -fPIC -O2 libdirac_fix.c -o $(SHIM)

clean:
	rm -f $(TARGET) $(DOUBAO_TARGET) $(SHIM)

deploy: $(TARGET) $(DOUBAO_TARGET) $(SHIM)
	@echo "Stopping service on soundbox..."
	@ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@$${SOUNDBOX_IP:-192.168.123.76} "/data/gemini/service.sh stop" || true
	@echo "Deploying binaries and configs..."
	@scp -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa $(TARGET) $(DOUBAO_TARGET) $(SHIM) service.sh root@$${SOUNDBOX_IP:-192.168.123.76}:/data/gemini/
	@ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@$${SOUNDBOX_IP:-192.168.123.76} "[ -f /data/gemini/client.conf ]" || scp -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa client.conf root@$${SOUNDBOX_IP:-192.168.123.76}:/data/gemini/
	@ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@$${SOUNDBOX_IP:-192.168.123.76} "chmod +x /data/gemini/bridge /data/gemini/doubao_client /data/gemini/service.sh && /data/gemini/service.sh start"
	@echo "Deployment complete."

.PHONY: all clean deploy
