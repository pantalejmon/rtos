/*
 * www.c — najmniejszy serwer HTTP na API netconn (docs/07, rozdz. 6).
 *
 * Przeglądarka łączy się z portem 80, wysyła zapytanie („GET / HTTP/1.1” i kilka
 * linii nagłówków), my odsyłamy odpowiedź i zamykamy połączenie:
 *
 *   netconn_new + bind(80) + listen       — raz, na starcie
 *   netconn_accept   … śpi do połączenia …   ← budzi nas wątek tcpip
 *   netconn_recv     … śpi do danych …
 *   netconn_write    odpowiedź: nagłówek HTTP + strona
 *   netconn_close / netconn_delete
 *
 * Wszystkie te wywołania blokują tylko to zadanie — jak os_sem_take. Reszta
 * systemu (pulpit, konsola, ping) działa w tym czasie normalnie.
 *
 * Strona to pulpit z ekranu: ten sam tekst z kolorami ANSI, zamieniony na HTML.
 * <meta http-equiv="refresh"> każe przeglądarce pobierać go co sekundę.
 */
#include "www.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "lwip/api.h"
#include "net.h"
#include "os.h"

/* Bufory w SRAM1 (.sram), żeby nie zajmować DTCM. Używa ich tylko to zadanie. */
static char text[3072] __attribute__((section(".sram")));
static char html[7168] __attribute__((section(".sram")));
static volatile uint32_t requests;

uint32_t www_requests(void)
{
    return requests;
}

/* ---- Tekst z kolorami ANSI → HTML ------------------------------------------ */

typedef struct {
    char  *buf;
    size_t len, cap;
} sbuf_t;

static void put(sbuf_t *b, const char *s)
{
    size_t n = strlen(s);
    if (b->len + n >= b->cap)
        n = b->cap - b->len - 1u;      /* obcinamy: lepiej niepełna strona niż przepełnienie */
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

/*
 * Sekwencja ANSI to ESC [ liczby oddzielone ; i litera m, np. "\x1b[1;31m"
 * (1 = pogrubienie, 31 = czerwony, 0 = wyłącz wszystko). Zamieniamy ją na
 * <span class="b c31">, a znaki specjalne HTML (< > &) na encje.
 */
static size_t ansi_to_html(const char *in, char *out, size_t cap)
{
    sbuf_t b = { out, 0, cap };
    bool open = false;
    out[0] = '\0';
    while (*in != '\0')
    {
        if (in[0] == '\x1b' && in[1] == '[')
        {
            in += 2;
            bool bold = false;
            unsigned color = 0;
            while (*in != '\0' && *in != 'm')
            {
                unsigned v = 0;
                while (*in >= '0' && *in <= '9')
                    v = v * 10u + (unsigned)(*in++ - '0');
                if (v == 1u)
                    bold = true;
                else if (v >= 30u && v <= 37u)
                    color = v;
                if (*in == ';')
                    in++;
                else if (*in != 'm' && *in != '\0')
                    in++;               /* nieznany znak w sekwencji — pomiń */
            }
            if (*in == 'm')
                in++;
            if (open)
                put(&b, "</span>");
            open = bold || color != 0u;
            if (open)
            {
                char tag[32];
                snprintf(tag, sizeof tag, "<span class=\"%s c%u\">", bold ? "b" : "", color);
                put(&b, tag);
            }
            continue;
        }
        char c = *in++;
        if (c == '<')
            put(&b, "&lt;");
        else if (c == '>')
            put(&b, "&gt;");
        else if (c == '&')
            put(&b, "&amp;");
        else
        {
            char s[2] = { c, '\0' };
            put(&b, s);
        }
    }
    if (open)
        put(&b, "</span>");
    return b.len;
}

/* ---- HTTP -------------------------------------------------------------------- */

static const char page_head[] =
    "HTTP/1.0 200 OK\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "\r\n"
    "<!doctype html><html lang=\"pl\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width\">"
    "<meta http-equiv=\"refresh\" content=\"1\">"
    "<title>" NET_HOSTNAME "</title><style>"
    "body{background:#111;color:#ddd;margin:16px;font:14px/1.35 monospace}"
    "pre{margin:0;overflow-x:auto}.b{font-weight:bold}"
    ".c31{color:#ff6b6b}.c32{color:#6bdc6b}.c33{color:#f2d24b}.c36{color:#5fd0e0}"
    "</style></head><body><pre>";
static const char page_tail[] = "</pre></body></html>\n";

static const char not_found[] =
    "HTTP/1.0 404 Not Found\r\n"
    "Content-Type: text/plain; charset=utf-8\r\n"
    "Connection: close\r\n"
    "\r\n"
    "404: tu nic nie ma, sprobuj /\n";

/*
 * Czyta zapytanie aż do pustej linii (koniec nagłówków: \r\n\r\n). Zapamiętuje
 * tylko początek — „GET / ” wystarczy, żeby wiedzieć, o co chodzi. Resztę
 * trzeba jednak odebrać: zamknięcie połączenia z nieprzeczytanymi danymi
 * lwIP (jak każdy stos TCP) kończy twardym zerwaniem (RST) zamiast FIN.
 */
static bool read_request(struct netconn *c, char *start, size_t cap)
{
    size_t got = 0;
    unsigned crlf = 0;                  /* ile kolejnych znaków z \r\n\r\n już widzieliśmy */
    struct netbuf *nb;
    while (netconn_recv(c, &nb) == ERR_OK)
    {
        /* netbuf to łańcuch kawałków — tyle, ile przyszło w kolejnych segmentach TCP. */
        do
        {
            void *data;
            u16_t len;
            netbuf_data(nb, &data, &len);
            for (u16_t i = 0; i < len; i++)
            {
                char ch = ((const char *)data)[i];
                if (got < cap - 1u)
                    start[got++] = ch;
                crlf = (ch == ((crlf & 1u) ? '\n' : '\r')) ? crlf + 1u : (ch == '\r' ? 1u : 0u);
            }
        } while (netbuf_next(nb) >= 0);
        netbuf_delete(nb);
        start[got] = '\0';
        if (crlf >= 4u)
            return true;
    }
    return false;                       /* klient się rozłączył albo milczał 2 s */
}

static void serve(struct netconn *c, www_page_fn page)
{
    /* Klient, który połączył się i nic nie wysłał, nie zablokuje serwera na zawsze. */
    netconn_set_recvtimeout(c, 2000);

    char req[16];
    if (!read_request(c, req, sizeof req))
        return;

    if (strncmp(req, "GET / ", 6) != 0)
    {
        netconn_write(c, not_found, sizeof not_found - 1u, NETCONN_NOCOPY);   /* stała we flashu */
        return;
    }

    page(text, sizeof text);
    size_t len = ansi_to_html(text, html, sizeof html);

    /* NOCOPY: lwIP nie kopiuje danych, tylko trzyma do nich wskaźnik — aż druga
     * strona potwierdzi odbiór (może to potrwać dłużej niż netconn_write).
     * Wolno tak tylko ze stałymi, które nigdy się nie zmienią (tu: we flashu).
     * Strona zmieni się przy następnym zapytaniu, więc ją lwIP kopiuje (COPY). */
    netconn_write(c, page_head, sizeof page_head - 1u, NETCONN_NOCOPY);
    netconn_write(c, html, len, NETCONN_COPY);
    netconn_write(c, page_tail, sizeof page_tail - 1u, NETCONN_NOCOPY);
    requests++;
}

void www_task(void *arg)
{
    www_page_fn page = (www_page_fn)arg;

    if (!net_wait_ready())
        return;                         /* brak sieci (QEMU) — zadanie się kończy */

    struct netconn *listener = netconn_new(NETCONN_TCP);
    netconn_bind(listener, IP_ADDR_ANY, 80);
    netconn_listen(listener);           /* backlog: TCP_DEFAULT_LISTEN_BACKLOG (lwipopts.h) */

    for (;;)
    {
        struct netconn *client;
        if (netconn_accept(listener, &client) != ERR_OK)
            continue;
        serve(client, page);
        netconn_close(client);
        netconn_delete(client);
    }
}
