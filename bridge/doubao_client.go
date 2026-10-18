package main

import (
	"bufio"
	"context"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"log"
	"math/rand"
	"net/http"
	"os"
	"os/exec"
	"os/signal"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/gorilla/websocket"
)

const (
	defaultEndpoint     = "wss://openspeech.bytedance.com/api/v3/duplex/realtime/dialogue"
	defaultResourceID   = "volc.speech.dialog"
	defaultModel        = "1.2.6.1"
	defaultVoice        = "zh_female_vv_jupiter_bigtts"
	defaultInstructions = "你是豆包语音助手，说话简洁自然、口语化。请在每次回复时简明扼要，直接回答最终答案与结论，不要输出思考过程或自我纠错的喃喃自语。当用户说结束对话或告别时，请礼貌简短告别。"

	voipFifoPath      = "/tmp/mico-voip-audio.fifo"
	sysfsLedRGBPath   = "/sys/devices/i2c-1/1-003c/led_rgb"
	libdiracFixPath   = "/data/gemini/libdirac_fix.so"
	defaultClientConf = "/data/gemini/client.conf"

	ledColorDoubaoGreen = 0x00ff00 // Vibrant Emerald Green (R:0, G:255, B:0)
)

type Config struct {
	Endpoint       string
	APIKey         string
	ResourceID     string
	Model          string
	Voice          string
	Instructions   string
	SilenceTimeout time.Duration
	ExitKeywords   []string
}

func loadClientConf(path string) map[string]string {
	conf := make(map[string]string)
	f, err := os.Open(path)
	if err != nil {
		return conf
	}
	defer f.Close()

	scanner := bufio.NewScanner(f)
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		parts := strings.SplitN(line, "=", 2)
		if len(parts) == 2 {
			k := strings.TrimSpace(parts[0])
			v := strings.TrimSpace(parts[1])
			v = strings.Trim(v, `"'`)
			conf[k] = v
		}
	}
	return conf
}

func setLedRing(color uint32) {
	_ = exec.Command("ubus", "call", "led", "shut_all").Run()
	f, err := os.OpenFile(sysfsLedRGBPath, os.O_WRONLY, 0644)
	if err == nil {
		defer f.Close()
		for i := 0; i < 12; i++ {
			fmt.Fprintf(f, "%d 0x%06x\n", i, color&0xFFFFFF)
		}
	}
}

func shutLedRing() {
	f, err := os.OpenFile(sysfsLedRGBPath, os.O_WRONLY, 0644)
	if err == nil {
		for i := 0; i < 12; i++ {
			fmt.Fprintf(f, "%d 0x000000\n", i)
		}
		f.Close()
	}
	_ = exec.Command("ubus", "call", "led", "shut_all").Run()
}

func execUbusCmd(args ...string) {
	cmd := exec.Command("ubus", args...)
	_ = cmd.Run()
}

func startVoipMode() {
	execUbusCmd("call", "mediaplayer", "set_voip_status", `{"voip_status":"start"}`)
	execUbusCmd("call", "mediaplayer", "player_play_operation", `{"action":"stop"}`)
	execUbusCmd("call", "mediaplayer", "set_player_quiet", `{"quiet":true}`)
	setLedRing(ledColorDoubaoGreen)
	execUbusCmd("call", "pnshelper", "event_notify", `{"src":3,"event":5}`)
}

func stopVoipMode() {
	execUbusCmd("call", "pnshelper", "event_notify", `{"src":3,"event":3}`)
	execUbusCmd("call", "mediaplayer", "set_voip_status", `{"voip_status":"stop"}`)
	execUbusCmd("call", "mediaplayer", "set_player_quiet", `{"quiet":false}`)
	shutLedRing()
}

type AudioPlayer struct {
	cmd      *exec.Cmd
	stdin    io.WriteCloser
	pcmChan  chan []byte
	stopChan chan struct{}
	mu       sync.Mutex
	active   bool
}

func newAudioPlayer() *AudioPlayer {
	p := &AudioPlayer{}
	p.restart()
	return p
}

func (p *AudioPlayer) restart() {
	p.mu.Lock()
	defer p.mu.Unlock()

	if p.stopChan != nil {
		select {
		case <-p.stopChan:
		default:
			close(p.stopChan)
		}
		p.stopChan = nil
	}
	if p.stdin != nil {
		_ = p.stdin.Close()
		p.stdin = nil
	}
	if p.cmd != nil && p.cmd.Process != nil {
		_ = p.cmd.Process.Kill()
		_ = p.cmd.Wait()
		p.cmd = nil
	}

	cmd := exec.Command("/usr/bin/aplay",
		"-D", "notify",
		"-r", "24000",
		"-f", "S16_LE",
		"-c", "1",
		"-t", "raw",
		"-B", "1000000",
		"-R", "250000",
		"-q",
	)
	if _, err := os.Stat(libdiracFixPath); err == nil {
		cmd.Env = append(os.Environ(), "LD_PRELOAD="+libdiracFixPath)
	}
	cmd.Stdout = nil
	cmd.Stderr = nil

	stdin, err := cmd.StdinPipe()
	if err != nil {
		log.Printf("[Player] StdinPipe error: %v", err)
		return
	}
	if err := cmd.Start(); err != nil {
		log.Printf("[Player] Start aplay error: %v", err)
		stdin.Close()
		return
	}
	p.cmd = cmd
	p.stdin = stdin
	p.pcmChan = make(chan []byte, 100)
	p.stopChan = make(chan struct{})
	p.active = true

	// Dedicated background worker writing to aplay stdin asynchronously
	go func(pipe io.WriteCloser, ch chan []byte, stop chan struct{}) {
		for {
			select {
			case data, ok := <-ch:
				if !ok || data == nil {
					return
				}
				if _, err := pipe.Write(data); err != nil {
					return
				}
			case <-stop:
				return
			}
		}
	}(stdin, p.pcmChan, p.stopChan)
}

func (p *AudioPlayer) Write(pcm []byte) error {
	p.mu.Lock()
	defer p.mu.Unlock()
	if !p.active || p.pcmChan == nil {
		return fmt.Errorf("player not active")
	}
	buf := make([]byte, len(pcm))
	copy(buf, pcm)
	select {
	case p.pcmChan <- buf:
		return nil
	default:
		// Queue full
		return nil
	}
}

func (p *AudioPlayer) Close(drain bool) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.active = false
	if p.stopChan != nil {
		select {
		case <-p.stopChan:
		default:
			close(p.stopChan)
		}
		p.stopChan = nil
	}
	if p.stdin != nil {
		_ = p.stdin.Close()
		p.stdin = nil
	}
	if p.cmd != nil && p.cmd.Process != nil {
		if drain {
			done := make(chan error, 1)
			go func() { done <- p.cmd.Wait() }()
			select {
			case <-done:
			case <-time.After(2 * time.Second):
				_ = p.cmd.Process.Kill()
				_ = p.cmd.Wait()
			}
		} else {
			_ = p.cmd.Process.Kill()
			_ = p.cmd.Wait()
		}
		p.cmd = nil
	}
}

func newUUID() string {
	b := make([]byte, 16)
	rand.Read(b)
	b[6] = (b[6] & 0x0f) | 0x40
	b[8] = (b[8] & 0x3f) | 0x80
	return fmt.Sprintf("%08x-%04x-%04x-%04x-%012x", b[0:4], b[4:6], b[6:8], b[8:10], b[10:16])
}

func runDoubaoSession(cfg *Config) error {
	log.Printf("[Doubao] Entering full-duplex session (voice=%s, model=%s)...", cfg.Voice, cfg.Model)
	startVoipMode()
	defer stopVoipMode()

	player := newAudioPlayer()
	defer player.Close(false)

	connectID := newUUID()
	headers := http.Header{}
	headers.Set("X-Api-Key", cfg.APIKey)
	headers.Set("X-Api-Resource-Id", cfg.ResourceID)
	headers.Set("X-Api-Connect-Id", connectID)

	tlsConfig := &tls.Config{}
	if certData, err := os.ReadFile("/etc/ssl/certs/ca-certificates.crt"); err == nil {
		pool := x509.NewCertPool()
		pool.AppendCertsFromPEM(certData)
		tlsConfig.RootCAs = pool
	}

	dialer := websocket.Dialer{
		TLSClientConfig:  tlsConfig,
		HandshakeTimeout: 10 * time.Second,
	}

	log.Printf("[Doubao] Connecting to %s...", cfg.Endpoint)
	conn, resp, err := dialer.Dial(cfg.Endpoint, headers)
	if err != nil {
		if resp != nil {
			log.Printf("[Doubao] Dial failed (HTTP %d, logid=%s): %v", resp.StatusCode, resp.Header.Get("X-Tt-Logid"), err)
		}
		return fmt.Errorf("dial: %w", err)
	}
	defer conn.Close()
	log.Printf("[Doubao] Connected! LogID: %s", resp.Header.Get("X-Tt-Logid"))

	// 1. Send session.create: Pure full-duplex configuration
	initEvent := map[string]interface{}{
		"type": "session.create",
		"session": map[string]interface{}{
			"model": cfg.Model,
			"audio": map[string]interface{}{
				"input": map[string]interface{}{
					"format": map[string]interface{}{
						"type": "pcm",
						"rate": 16000,
					},
				},
				"output": map[string]interface{}{
					"format": map[string]interface{}{
						"type": "pcm_s16le",
						"rate": 24000,
					},
					"voice": cfg.Voice,
				},
			},
			"instructions": cfg.Instructions,
			"turn_detection": map[string]interface{}{
				"type":                "server_vad",
				"threshold":           0.5,
				"prefix_padding_ms":   300,
				"silence_duration_ms": 800,
			},
		},
		"extension": map[string]interface{}{
			"dialog": map[string]interface{}{
				"extra": map[string]interface{}{
					"enable_user_query_exit": true,
				},
			},
		},
	}
	initJSON, _ := json.Marshal(initEvent)
	if err := conn.WriteMessage(websocket.TextMessage, initJSON); err != nil {
		return fmt.Errorf("send session.create: %w", err)
	}

	// Wait for session.created
	_, firstMsg, err := conn.ReadMessage()
	if err != nil {
		return fmt.Errorf("recv session.created: %w", err)
	}
	var sessCreated struct {
		Type string `json:"type"`
	}
	_ = json.Unmarshal(firstMsg, &sessCreated)
	if sessCreated.Type != "session.created" {
		log.Printf("[Doubao] Unexpected response: %s", string(firstMsg))
	} else {
		log.Printf("[Doubao] Session established successfully!")
	}

	// Send proactive greeting SayHello
	_ = conn.WriteMessage(websocket.TextMessage, []byte(`{"type":"speech_text_buffer.append","text":"你好！我是豆包，请问有什么可以帮你的？"}`))
	_ = conn.WriteMessage(websocket.TextMessage, []byte(`{"type":"speech_text_buffer.commit"}`))

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	var (
		writeMu           sync.Mutex
		playMu            sync.Mutex
		physicalPlayUntil time.Time
		exitAfterTurn     bool
		turnMu            sync.Mutex
		lastUserSpeech    = time.Now()
		silenceTimerMu    sync.Mutex
		sessionStartTime  = time.Now()
		ledReasserted     = 0
		xiaoaiStopped     = false
	)

	sendWSJSON := func(v interface{}) error {
		writeMu.Lock()
		defer writeMu.Unlock()
		data, err := json.Marshal(v)
		if err != nil {
			return err
		}
		return conn.WriteMessage(websocket.TextMessage, data)
	}

	resetSilenceTimer := func() {
		silenceTimerMu.Lock()
		lastUserSpeech = time.Now()
		silenceTimerMu.Unlock()
	}

	// Downlink Receiver Goroutine
	downlinkDone := make(chan struct{})
	go func() {
		defer close(downlinkDone)
		for {
			_, msgBytes, err := conn.ReadMessage()
			if err != nil {
				log.Printf("[Doubao] Downlink read terminated: %v", err)
				return
			}

			var event struct {
				Type     string `json:"type"`
				Delta    string `json:"delta"`
				Text     string `json:"text"`
				Response struct {
					Status string `json:"status"`
				} `json:"response"`
				Error struct {
					Message string `json:"message"`
					Code    string `json:"code"`
				} `json:"error"`
			}
			if err := json.Unmarshal(msgBytes, &event); err != nil {
				continue
			}

			switch event.Type {
			case "response.output_audio.started":
				playMu.Lock()
				// If a new response starts while old response is still physically playing (barge-in transition), flush old audio
				if physicalPlayUntil.After(time.Now()) {
					player.restart()
				}
				physicalPlayUntil = time.Now()
				playMu.Unlock()

			case "response.output_audio.delta":
				if event.Delta != "" {
					rawPCM, err := base64.StdEncoding.DecodeString(event.Delta)
					if err == nil && len(rawPCM) > 0 {
						_ = player.Write(rawPCM)

						playDur := time.Duration(float64(len(rawPCM)) / 48000.0 * float64(time.Second))
						playMu.Lock()
						now := time.Now()
						if physicalPlayUntil.Before(now) {
							physicalPlayUntil = now
						}
						physicalPlayUntil = physicalPlayUntil.Add(playDur)
						playMu.Unlock()
					}
				}

			case "response.output_audio.done":
				playMu.Lock()
				until := physicalPlayUntil
				playMu.Unlock()

				turnMu.Lock()
				shouldExit := exitAfterTurn
				turnMu.Unlock()

				if shouldExit {
					remaining := time.Until(until) + 300*time.Millisecond
					if remaining > 0 {
						log.Printf("[Doubao] Exit requested. Waiting %v for farewell audio to finish playback...", remaining)
						time.Sleep(remaining)
					}
					_ = sendWSJSON(map[string]string{"type": "session.close"})
					cancel()
					return
				}

				// AI finished speaking; start 10s silence countdown from the moment physical playback finishes
				go func(t time.Time) {
					wait := time.Until(t)
					if wait > 0 {
						time.Sleep(wait)
					}
					resetSilenceTimer()
				}(until)

			case "conversation.item.input_audio_transcription.delta", "conversation.item.input_audio_transcription.completed":
				text := strings.TrimSpace(event.Text)
				if text != "" {
					resetSilenceTimer()
					log.Printf("🗣️  [User]: %s", text)
					textLower := strings.ToLower(text)
					for _, kw := range cfg.ExitKeywords {
						if strings.Contains(textLower, kw) {
							log.Printf("[Doubao] Exit keyword '%s' matched in user speech.", kw)
							turnMu.Lock()
							exitAfterTurn = true
							turnMu.Unlock()
							break
						}
					}
				}

			case "response.output_text.delta":
				if event.Delta != "" {
					log.Printf("🤖 [Doubao]: %s", event.Delta)
				}

			case "response.canceled":
				log.Printf("[Doubao] >>> Server confirmed barge-in/cancel. Silencing speaker.")
				player.restart()
				playMu.Lock()
				physicalPlayUntil = time.Time{}
				playMu.Unlock()
				resetSilenceTimer()

			case "error":
				log.Printf("⚠️ [Doubao Error %s]: %s", event.Error.Code, event.Error.Message)
			}
		}
	}()

	// Open FIFO with O_RDWR to prevent EOF
	fifo, err := os.OpenFile(voipFifoPath, os.O_RDWR, 0666)
	if err != nil {
		return fmt.Errorf("open voip fifo: %w", err)
	}
	defer fifo.Close()

	// Dedicated FIFO Reader Goroutine
	pcmChan := make(chan []byte, 50)
	go func() {
		buf := make([]byte, 640) // 20ms of 16kHz S16_LE mono PCM (320 samples * 2 bytes)
		for {
			n, err := io.ReadFull(fifo, buf)
			if err != nil {
				select {
				case <-ctx.Done():
					return
				default:
					time.Sleep(10 * time.Millisecond)
					continue
				}
			}
			chunk := make([]byte, n)
			copy(chunk, buf[:n])
			select {
			case pcmChan <- chunk:
			case <-ctx.Done():
				return
			}
		}
	}()

	log.Printf("[Doubao] Upstream audio pipeline active (Hardware AEC native direct pass)...")
	discardFrames := 15 // Discard first 300ms of audio (XiaoAi wake-up audio remnant)
	lastFrameTime := time.Now()

	ticker := time.NewTicker(200 * time.Millisecond)
	defer ticker.Stop()

	for {
		select {
		case <-ctx.Done():
			return nil
		case <-downlinkDone:
			return nil

		case <-ticker.C:
			now := time.Now()

			// XiaoAi cloud fallback TTS arrives ~1.0s after wakeup; intercept and stop it again at t=1.0s
			if !xiaoaiStopped && now.Sub(sessionStartTime) >= 1000*time.Millisecond {
				execUbusCmd("call", "mediaplayer", "player_play_operation", `{"action":"stop"}`)
				xiaoaiStopped = true
			}

			// Re-assert Doubao Green LED at t=1000ms and t=2200ms (after XiaoAi's shut_led at ~1.6s fires)
			if ledReasserted == 0 && now.Sub(sessionStartTime) >= 1000*time.Millisecond {
				setLedRing(ledColorDoubaoGreen)
				ledReasserted = 1
			} else if ledReasserted == 1 && now.Sub(sessionStartTime) >= 2200*time.Millisecond {
				setLedRing(ledColorDoubaoGreen)
				ledReasserted = 2
			}

			// Check silence timeout
			silenceTimerMu.Lock()
			elapsed := time.Since(lastUserSpeech)
			silenceTimerMu.Unlock()

			playMu.Lock()
			isSpeaking := now.Before(physicalPlayUntil.Add(200 * time.Millisecond))
			playMu.Unlock()

			// Only trigger silence timeout when AI is NOT speaking and user has been silent for SilenceTimeout
			if !isSpeaking && now.Sub(sessionStartTime) >= 3000*time.Millisecond && elapsed >= cfg.SilenceTimeout {
				log.Printf("[Doubao] Silence timeout (%v) reached with no user speech. Closing session.", cfg.SilenceTimeout)
				_ = sendWSJSON(map[string]string{"type": "session.close"})
				cancel()
				return nil
			}

			// Watchdog: If no PCM frames read for >= 1000ms, re-assert voip capture
			if time.Since(lastFrameTime) >= 1000*time.Millisecond {
				execUbusCmd("call", "pnshelper", "event_notify", `{"src":3,"event":5}`)
				lastFrameTime = time.Now()
			}

		case pcmBuf := <-pcmChan:
			lastFrameTime = time.Now()

			if discardFrames > 0 {
				discardFrames--
				continue
			}

			// Stream hardware AEC-processed 16kHz PCM audio directly to Volcengine!
			// No artificial RMS gating, no fake zero-silence frames.
			b64Data := base64.StdEncoding.EncodeToString(pcmBuf)
			_ = sendWSJSON(map[string]interface{}{
				"type":  "input_audio_buffer.append",
				"audio": b64Data,
			})
		}
	}
}

func main() {
	log.SetFlags(log.Ldate | log.Ltime | log.Lmicroseconds)

	confPath := flag.String("conf", defaultClientConf, "Path to client.conf")
	apiKeyFlag := flag.String("key", "", "Volcengine API Key")
	voiceFlag := flag.String("voice", "", "Doubao Voice")
	modelFlag := flag.String("model", "", "Doubao Model version")
	flag.Parse()

	conf := loadClientConf(*confPath)

	apiKey := *apiKeyFlag
	if apiKey == "" {
		apiKey = conf["DOUBAO_API_KEY"]
	}
	if apiKey == "" {
		apiKey = os.Getenv("DOUBAO_API_KEY")
	}
	if apiKey == "" {
		if keyBytes, err := os.ReadFile("/data/gemini/doubaokey.md"); err == nil {
			apiKey = strings.TrimSpace(string(keyBytes))
		}
	}
	if apiKey == "" {
		log.Fatalf("Error: No Doubao API Key provided! Please set DOUBAO_API_KEY in %s", *confPath)
	}

	voice := *voiceFlag
	if voice == "" {
		voice = conf["DOUBAO_VOICE"]
	}
	if voice == "" {
		voice = defaultVoice
	}

	model := *modelFlag
	if model == "" {
		model = conf["DOUBAO_MODEL"]
	}
	if model == "" {
		model = defaultModel
	}

	silenceSec := 10
	if s, ok := conf["SILENCE_TIMEOUT"]; ok && s != "" {
		if sec, err := strconv.Atoi(s); err == nil && sec > 0 {
			silenceSec = sec
		}
	}

	exitKeywords := []string{"结束对话", "再见", "退出", "退下", "拜拜"}
	if kw, ok := conf["EXIT_KEYWORDS"]; ok && kw != "" {
		parts := strings.Split(kw, ",")
		var list []string
		for _, p := range parts {
			p = strings.TrimSpace(p)
			if p != "" {
				list = append(list, p)
			}
		}
		if len(list) > 0 {
			exitKeywords = list
		}
	}

	cfg := &Config{
		Endpoint:       defaultEndpoint,
		APIKey:         apiKey,
		ResourceID:     defaultResourceID,
		Model:          model,
		Voice:          voice,
		Instructions:   defaultInstructions,
		SilenceTimeout: time.Duration(silenceSec) * time.Second,
		ExitKeywords:   exitKeywords,
	}

	// Capture interrupt signals for graceful cleanup
	sigChan := make(chan os.Signal, 1)
	signal.Notify(sigChan, os.Interrupt, syscall.SIGTERM)
	go func() {
		<-sigChan
		log.Println("[Doubao] Interrupt signal received. Restoring standby...")
		stopVoipMode()
		os.Exit(0)
	}()

	if err := runDoubaoSession(cfg); err != nil {
		log.Printf("[Doubao] Session exited with error: %v", err)
	}
	log.Printf("[Doubao] Standby restored.")
}
