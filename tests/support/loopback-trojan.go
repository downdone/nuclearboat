// D19.3、D19.6 · managed-forwarding 的一次性 TLS 对端。用本机 Go 标准库离线构建。
// 根和叶私钥仅在内存。两端只监听本机临时端口，不按客户端提供的地址拨号。
package main

import (
	"bufio"
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"math/big"
	"net"
	"net/http"
	"os"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

type settings struct {
	Password string
	Stamp    string
	Mismatch bool
	Domain   bool
	Vless    bool
}

func require(ok bool) {
	if !ok {
		os.Exit(2)
	}
}

func certificates(options settings) (*tls.Config, string) {
	now := time.Now()
	root := &x509.Certificate{
		SerialNumber: big.NewInt(1), Subject: pkix.Name{CommonName: "nuclearboat loopback"},
		NotBefore: now.Add(-time.Hour), NotAfter: now.Add(time.Hour),
		BasicConstraintsValid: true, IsCA: true, KeyUsage: x509.KeyUsageCertSign,
	}
	leaf := &x509.Certificate{
		SerialNumber: big.NewInt(2),
		NotBefore: root.NotBefore, NotAfter: root.NotAfter,
		KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	if options.Domain {
		// 仅含 DNS SAN，不含回环 IP。两次握手的区别是客户端选择的验证身份。
		leaf.DNSNames = []string{"peer.invalid"}
	} else if options.Mismatch {
		leaf.IPAddresses = []net.IP{net.IPv4(127, 0, 0, 2)}
	} else {
		leaf.IPAddresses = []net.IP{net.IPv4(127, 0, 0, 1)}
	}
	caKey, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	require(err == nil)
	rootDER, err := x509.CreateCertificate(rand.Reader, root, root, &caKey.PublicKey, caKey)
	require(err == nil)
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	require(err == nil)
	leafDER, err := x509.CreateCertificate(rand.Reader, leaf, root, &key.PublicKey, caKey)
	require(err == nil)
	pair := tls.Certificate{Certificate: [][]byte{leafDER}, PrivateKey: key}
	return &tls.Config{MinVersion: tls.VersionTLS12, Certificates: []tls.Certificate{pair}},
		string(pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: rootDER}))
}

func listen() net.Listener {
	l, err := net.Listen("tcp4", "127.0.0.1:0")
	require(err == nil)
	return l
}

func getProbe(r io.Reader) (*http.Request, bool) {
	req, err := http.ReadRequest(bufio.NewReader(io.LimitReader(r, 8192)))
	return req, err == nil && req.Method == "GET" && req.RequestURI == "/probe" &&
		req.ContentLength == 0 && len(req.TransferEncoding) == 0
}

// 只传有界分类。TLS 错误原文可能带入地址、证书字段或收到的数据。
func handshakeFailure(err error) int32 {
	switch {
	case errors.Is(err, os.ErrDeadlineExceeded):
		return 1
	case errors.Is(err, io.EOF), errors.Is(err, io.ErrUnexpectedEOF):
		return 2
	case strings.Contains(err.Error(), "remote error: tls:"):
		return 3
	case strings.Contains(err.Error(), "first record"):
		return 4
	case strings.Contains(err.Error(), "cipher suite"):
		return 5
	case strings.Contains(err.Error(), "tls:"):
		return 6
	default:
		return 7
	}
}

func main() {
	// 管道关闭立即收尾。宿主异常时另有兜底时限，子进程不接收命令行秘密。
	time.AfterFunc(90*time.Second, func() { os.Exit(3) })
	input := bufio.NewReader(io.LimitReader(os.Stdin, 1024))
	line, err := input.ReadBytes('\n')
	var options settings
	require(err == nil && json.Unmarshal(line, &options) == nil &&
		len(options.Password) == 32 && len(options.Stamp) == 32)
	config, root := certificates(options)
	target, upstream := listen(), listen()
	port := target.Addr().(*net.TCPAddr).Port
	var prefix []byte
	if options.Vless {
		id, err := hex.DecodeString(options.Password)
		require(err == nil && len(id) == 16)
		prefix = append([]byte{0}, id...)
		prefix = append(prefix, 0, 1, byte(port>>8), byte(port), 1, 127, 0, 0, 1)
	} else {
		prefix = fmt.Appendf(nil, "%x\r\n", sha256.Sum224([]byte(options.Password)))
		prefix = append(prefix, 1, 1, 127, 0, 0, 1, byte(port>>8), byte(port), '\r', '\n')
	}
	expectedSNI := ""
	if options.Domain {
		expectedSNI = "peer.invalid"
		if options.Mismatch {
			expectedSNI = "wrong.invalid"
		}
	}
	var handshakes, alerts, verified, connections, accepted, replies, failed atomic.Int32
	var hellos, matchingSNI, handshakeError, handshakeMillis atomic.Int32
	config.GetConfigForClient = func(hello *tls.ClientHelloInfo) (*tls.Config, error) {
		hellos.Add(1)
		if hello.ServerName == expectedSNI {
			matchingSNI.Add(1)
		}
		return nil, nil
	}
	var servers sync.WaitGroup
	serve := func(l net.Listener, run func(net.Conn)) {
		servers.Add(1)
		go func() {
			defer servers.Done()
			for {
				socket, err := l.Accept()
				if err != nil {
					return
				}
				socket.SetDeadline(time.Now().Add(5 * time.Second))
				run(socket)
				socket.Close()
			}
		}()
	}
	serve(target, func(c net.Conn) {
		connections.Add(1)
		req, ok := getProbe(c)
		if !ok || req.Header.Get("X-Test-Hop") != options.Stamp {
			failed.Add(1)
			return
		}
		accepted.Add(1)
		fmt.Fprintf(c, "HTTP/1.1 200 OK\r\nContent-Length: 32\r\nConnection: close\r\n\r\n%s", options.Stamp)
	})
	serve(upstream, func(c net.Conn) {
		start := time.Now()
		secured := tls.Server(c, config)
		err := secured.Handshake()
		handshakeMillis.Store(int32(time.Since(start).Milliseconds()))
		if err != nil {
			if strings.Contains(err.Error(), "remote error: tls:") && strings.Contains(err.Error(), "certificate") {
				alerts.Add(1)
			} else {
				handshakeError.Store(handshakeFailure(err))
				failed.Add(1)
			}
			return
		}
		defer secured.Close()
		handshakes.Add(1)
		header := make([]byte, len(prefix))
		if _, err := io.ReadFull(secured, header); err != nil || !bytes.Equal(header, prefix) {
			failed.Add(1)
			return
		}
		req, ok := getProbe(secured)
		if !ok || req.Header.Get("X-Test-Hop") != "" {
			failed.Add(1)
			return
		}
		verified.Add(1)
		dest, err := net.DialTimeout("tcp4", target.Addr().String(), 2*time.Second)
		if err != nil {
			failed.Add(1)
			return
		}
		defer dest.Close()
		dest.SetDeadline(time.Now().Add(3 * time.Second))
		req.Header.Set("X-Test-Hop", options.Stamp)
		if req.Write(dest) != nil {
			failed.Add(1)
			return
		}
		body, err := io.ReadAll(io.LimitReader(dest, 8192))
		if err != nil || !bytes.HasSuffix(body, []byte("\r\n\r\n"+options.Stamp)) {
			failed.Add(1)
			return
		}
		if options.Vless {
			body = append([]byte{0, 0}, body...)
		}
		if n, err := secured.Write(body); err != nil || n != len(body) {
			failed.Add(1)
			return
		}
		replies.Add(1)
	})
	output := json.NewEncoder(os.Stdout)
	require(output.Encode(map[string]any{
		"root": root, "upstream": upstream.Addr().(*net.TCPAddr).Port, "target": port,
	}) == nil)
	io.Copy(io.Discard, input)
	upstream.Close()
	target.Close()
	servers.Wait()
	require(output.Encode(map[string]int32{
		"hellos": hellos.Load(), "matchingSNI": matchingSNI.Load(), "handshakeError": handshakeError.Load(),
		"handshakeMillis": handshakeMillis.Load(),
		"handshakes": handshakes.Load(), "certificateAlerts": alerts.Load(),
		"verified": verified.Load(), "targetConnections": connections.Load(),
		"accepted": accepted.Load(), "replies": replies.Load(), "failed": failed.Load(),
	}) == nil)
}
