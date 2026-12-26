/*
 * mon_login.c - the log-in of one terminal (mon_login.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_device_records.h"
#include "mon_terminal_state.h"
#include "mon_login.h"

#include <stdio.h>
#include <string.h>

#include "mon_command.h"
#include "mon_file_table.h"

enum { AT_NAME, AT_PASSWORD, AT_CHECK, AT_END, AT_REFUSED };

#define CTRL_A 001u
#define BEL    007u
#define CTRL_Q 021u
#define ESCAPE 033u
#define DEL    0177u
#define TICKS_MAX 8u

static void put(const MonSession *s, const char *text)
{
    for (; s->console != NULL && s->console->write_char != NULL && *text != '\0'; text++)
    {
        s->console->write_char(s->console->context, (unsigned char)*text);
    }
}

/* The TAD driver's messages at the places nd-lang docs/measurements/tad-driver-wire-2026-12-07.md
 * section 3 shows them; nothing on a terminal without a link. */
static void link_sync(const MonSession *s, uint16_t word)
{
    if (s->link != NULL)
    {
        s->link->sync(s->link->ctx, word);
    }
}

static void link_escape(const MonSession *s, bool on)
{
    if (s->link != NULL)
    {
        s->link->escape_enable(s->link->ctx, on);
    }
}

static void link_echo(const MonSession *s, uint8_t strategy)
{
    if (s->link != NULL)
    {
        s->link->echo(s->link->ctx, strategy);
    }
}

static void date_line(MonSession *s)
{
    MonSession *before = mon_session_serve(s);
    mon_command_print_date();
    (void)mon_session_serve(before);
}

static void ask_name(MonLogIn *l)
{
    l->state = AT_NAME;
    l->user_len = 0;
    put(l->session, "ENTER ");
}

/* The system is unavailable (SET-UNAVAILABLE): "SYSTEM UNAVAILABLE" CR LF with no CR LF before it, then the text
 * with each '$' a CR LF, and nothing more; no header, no ENTER (nd-lang docs/measurements/log-in-out-2026-12-02.md:
 * after a boot every terminal but the console answered ESCAPE so; SET-UNAVAILABLE DOWN FOR MAINT.$AT 11:30$ gave
 * the two text lines under it). SET-UNAVAILABLE takes only a text that ends in '$' (mon_command_line.c). */
static void refusal(const MonSession *s)
{
    char one[2] = {0, 0};
    put(s, "SYSTEM UNAVAILABLE\r\n");
    for (const char *p = mon_system()->unavailable_text; *p != '\0'; p++)
    {
        one[0] = *p;
        put(s, *p == '$' ? "\r\n" : one);
    }
}

/* The date line and " SINTRAN III - VSX/500 L" CR LF, as the log-in header prints them (and as a host
 * prints them at boot, sintranx D15). */
void mon_login_print_header(MonSession *session)
{
    date_line(session);
    put(session, " SINTRAN III - VSX/500 L\r\n");
}

void mon_login_begin(MonLogIn *l, MonSession *session)
{
    memset(l, 0, sizeof *l);
    l->session = session;
    /* Terminal 1 logs in also while the system is unavailable (ND-60.128.5 SET-UNAVAILABLE: "available only for
     * terminal 1"; the lane-2 console always could). */
    if (mon_system()->unavailable && session->terminal_no != 1u)
    {
        l->state = AT_REFUSED;
        refusal(session);
        return;
    }
    session->logging_in = true;
    put(session, "\r\n");
    mon_login_print_header(session);
    if (mon_system()->system_name[0] != '\0')
    {
        put(session, mon_system()->system_name);
        put(session, "\r\n");
    }
    /* A TAD: 7SYCN 0002 between the banner and "CR LF ENTER " (section 2) */
    link_sync(session, 0x0002u);
    put(session, "\r\n");
    ask_name(l);
}

static void name_byte(MonLogIn *l, uint8_t c)
{
    const char echo[2] = {(char)c, '\0'};
    if (c == CTRL_A || c == DEL)
    {
        /* With nothing typed the echo was not measured: none (inference). */
        if (l->user_len > 0)
        {
            l->user_len--;
            put(l->session, "^");
        }
    }
    else if (c == CTRL_Q)
    {
        l->user_len = 0;
        put(l->session, "_\r\n");
    }
    else if (c == ESCAPE)
    {
        put(l->session, "\007");
    }
    else if (c == '\r')
    {
        l->user[l->user_len] = '\0';
        l->password_len = 0;
        l->state = AT_PASSWORD;
        /* A TAD: CR LF; 7SYCN 0003; 7CESC 00 | "PASSWORD: "; 7ECKM FFh (section 3) */
        put(l->session, "\r\n");
        link_sync(l->session, 0x0003u);
        link_escape(l->session, false);
        put(l->session, "PASSWORD: ");
        link_echo(l->session, 0xFFu);
    }
    else if (c != 0u)
    {
        /* A TAD after 7ECKM 01: the partner echoes, SINTRAN sends nothing (section 3) */
        if (l->session->link == NULL || !l->session->link->partner_echoes)
        {
            put(l->session, echo);
        }
        if (l->user_len < sizeof l->user - 1u)
        {
            l->user[l->user_len++] = (char)c;
        }
    }
}

int mon_login_byte(MonLogIn *l, uint8_t ch)
{
    const uint8_t c = (uint8_t)(ch & 0177u);
    if (l->state == AT_REFUSED)
    {
        /* each ESCAPE got the same answer (log-in-out-2026-12-02.md); other bytes: nothing measured, none echoed */
        if (c == ESCAPE)
        {
            refusal(l->session);
        }
        return MON_LOGIN_MORE;
    }
    if (l->state == AT_NAME)
    {
        name_byte(l, c);
        return MON_LOGIN_MORE;
    }
    if (l->state != AT_PASSWORD)
    {
        return MON_LOGIN_MORE;
    }
    if (c == ESCAPE)
    {
        mon_password_wipe(l->password, sizeof l->password);
        put(l->session, "\r\n");
        ask_name(l);
    }
    else if (c == '\r')
    {
        l->password[l->password_len] = '\0';
        l->state = AT_CHECK;
        return MON_LOGIN_CHECK;
    }
    else if (c != 0u && l->password_len < sizeof l->password - 1u)
    {
        l->password[l->password_len++] = (char)c;
    }
    return MON_LOGIN_MORE;
}

uint32_t mon_login_delay_ms(const MonLogIn *l)
{
    return l->session->log_in_failures * 1000u;
}

int mon_login_done(MonLogIn *l, bool right)
{
    mon_password_wipe(l->password, sizeof l->password);
    if (right && mon_session_set_user(l->session, l->user) == MON_PASSWORD_OK)
    {
        l->state = AT_END;
        /* The log-in clears only bit 2 of the mode (stop on a full page), measured on lane 2 (nd-lang
         * commands TML, probe GTMOB, docs/measurements/terminal-mode-over-login-2026-12-12.md): 17B before
         * the log-out gave 13B after the next log-in, 10B gave 10B. The manual says every parameter is set
         * to NO (@TERMINAL-MODE, ND-60.128.5 page 299); SINTRAN III VSX/500 L does not do that. The mode is
         * the terminal's (mon_device_records.h), so the record gets it too. */
        mon_terminal_mode_of(l->session->terminal_no,
                             l->session->terminals[1].terminal_mode & ~MON_DEVICE_MODE_LOGIN_CLEARS);
        l->session->terminals[1].page_screen = 0;
        /* A TAD: CR LF; 7ECKM 01; "OK"; 7SYCN 0006; 7CESC 01 | CR LF (section 3) */
        put(l->session, "\r\n");
        link_echo(l->session, 0x01u);
        put(l->session, "OK");
        link_sync(l->session, 0x0006u);
        link_escape(l->session, true);
        put(l->session, "\r\n");
        l->session->logging_in = false;
        /* The terminal's scratch file is open from the log-in (BUGS.md M231): on lane 2 (boot 197, SYSTEM on
         * terminal 1) the first LIST-OPEN-FILES,, after log-in, with no program run, listed
         * "FILE NUMBER 000100 : (PACK-ONE:SCRATCH)SCRATCH01:DATA;1". The file table is the served session's, so
         * the session that logged in is served for the open. Whether the log-in or the first command opens it
         * is not told apart by that boot. mon_ensure_scratch_file keeps its own rules (only when configured,
         * not after a program of this log-in closed it); its answer is not a log-in failure. */
        MonSession *served = mon_session_serve(l->session);
        (void)mon_ensure_scratch_file();
        (void)mon_session_serve(served);
        return MON_LOGIN_IN;
    }
    l->session->log_in_failures++;
    l->ticks = 0;
    put(l->session, "\r\n\r\n");
    ask_name(l);
    return MON_LOGIN_MORE;
}

int mon_login_tick(MonLogIn *l)
{
    if (l->state == AT_END)
    {
        return MON_LOGIN_MORE;
    }
    if (l->state == AT_REFUSED)
    {
        /* refused: no log-in is on its way, the terminal is free again with nothing printed */
        return MON_LOGIN_ABORTED;
    }
    if (++l->ticks < TICKS_MAX)
    {
        put(l->session, "\007\007");
        return MON_LOGIN_MORE;
    }
    l->state = AT_END;
    mon_password_wipe(l->password, sizeof l->password);
    put(l->session, "\r\n *** ABORTED BY SYSTEM ***\r\n");
    date_line(l->session);
    put(l->session, "--EXIT--\r\n");
    l->session->logging_in = false;
    return MON_LOGIN_ABORTED;
}
