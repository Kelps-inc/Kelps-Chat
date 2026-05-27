/**
 * thread.c — Implementação da abstração de threads e mutex multiplataforma
 *
 * Cada função possui duas implementações separadas por diretiva de
 * pré-processador: uma para Windows (WinAPI) e outra para POSIX (pthreads).
 * Isso mantém o código organizado e facilita a adição de novas plataformas.
 *
 * ─── Decisões de design ──────────────────────────────────────────────────
 *  • thread_detach no Windows: CloseHandle() libera o handle sem aguardar
 *    o término da thread — comportamento equivalente ao pthread_detach().
 *  • mutex no Windows: CreateMutex(NULL, FALSE, NULL) cria um mutex sem
 *    nome, inicialmente desbloqueado (FALSE = não owned).
 *  • mutex no POSIX: pthread_mutex_init com NULL usa atributos padrão
 *    (tipo PTHREAD_MUTEX_DEFAULT), suficiente para uso não recursivo.
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#include "thread.h"

/* ═══════════════════════════════════════════════════════════════════════════
 * Implementação Windows (WinAPI)
 * ═══════════════════════════════════════════════════════════════════════════ */
#ifdef _WIN32

/**
 * thread_create (Windows) — Cria uma thread usando CreateThread().
 *
 * CreateThread() retorna NULL em caso de falha; nesse caso retorna -1
 * para sinalizar erro de forma consistente com a API POSIX.
 */
int thread_create(thread_t *thread, thread_fn fn, void *arg)
{
    *thread = CreateThread(
        NULL,   /* atributos de segurança padrão     */
        0,      /* tamanho padrão da pilha           */
        fn,     /* função de entrada da thread       */
        arg,    /* argumento passado para fn         */
        0,      /* thread iniciada imediatamente     */
        NULL    /* sem necessidade do ID da thread   */
    );

    return *thread == NULL ? -1 : 0;
}

/**
 * thread_detach (Windows) — Libera o handle sem esperar a thread terminar.
 *
 * No Windows não existe "detach" explícito como no POSIX. Fechar o handle
 * antes da thread terminar equivale ao comportamento de pthread_detach():
 * a thread continua rodando, mas seus recursos são liberados pelo SO
 * quando ela encerrar.
 */
void thread_detach(thread_t thread)
{
    CloseHandle(thread);
}

/**
 * thread_join (Windows) — Espera a thread terminar e libera o handle.
 *
 * INFINITE faz a espera sem timeout. Após o término, o handle deve ser
 * fechado para evitar vazamento de recurso de kernel.
 */
void thread_join(thread_t thread)
{
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}

/**
 * mutex_init (Windows) — Cria um mutex de kernel sem nome.
 *
 * O segundo parâmetro (FALSE) indica que o mutex não é "owned" pelo
 * thread criador — ou seja, começa no estado desbloqueado.
 */
int mutex_init(mutex_t *mutex)
{
    *mutex = CreateMutex(
        NULL,   /* atributos de segurança padrão */
        FALSE,  /* não owned: começa liberado    */
        NULL    /* sem nome (anônimo)            */
    );

    return *mutex == NULL ? -1 : 0;
}

/**
 * mutex_destroy (Windows) — Libera o handle do mutex.
 */
void mutex_destroy(mutex_t *mutex)
{
    CloseHandle(*mutex);
}

/**
 * mutex_lock (Windows) — Adquire o mutex; bloqueia se já estiver tomado.
 *
 * WaitForSingleObject com INFINITE aguarda indefinidamente até que o
 * mutex seja liberado por outro thread.
 */
void mutex_lock(mutex_t *mutex)
{
    WaitForSingleObject(*mutex, INFINITE);
}

/**
 * mutex_unlock (Windows) — Libera o mutex, permitindo que outra thread
 * o adquira.
 */
void mutex_unlock(mutex_t *mutex)
{
    ReleaseMutex(*mutex);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Implementação POSIX (pthreads)
 * ═══════════════════════════════════════════════════════════════════════════ */
#else

/**
 * thread_create (POSIX) — Cria uma thread usando pthread_create().
 *
 * pthread_create() retorna 0 em sucesso e um código de erro positivo em
 * falha; como nossa API retorna 0/-1, propagamos diretamente pois
 * pthread_create retorna 0 em sucesso (compatível).
 */
int thread_create(thread_t *thread, thread_fn fn, void *arg)
{
    /* NULL no segundo argumento usa atributos padrão de thread. */
    return pthread_create(thread, NULL, fn, arg);
}

/**
 * thread_detach (POSIX) — Marca a thread como destacada.
 *
 * Após o detach, pthread_join() não deve ser chamado sobre essa thread.
 * Seus recursos são liberados automaticamente ao término.
 */
void thread_detach(thread_t thread)
{
    pthread_detach(thread);
}

/**
 * thread_join (POSIX) — Aguarda o término de uma thread.
 *
 * O segundo argumento (NULL) descarta o valor de retorno da thread.
 */
void thread_join(thread_t thread)
{
    pthread_join(thread, NULL);
}

/**
 * mutex_init (POSIX) — Inicializa o mutex com atributos padrão.
 *
 * Retorna 0 em sucesso (mesmo valor que pthread_mutex_init), o que
 * torna a chamada compatível com a API do Windows (também 0 = ok).
 */
int mutex_init(mutex_t *mutex)
{
    return pthread_mutex_init(mutex, NULL);
}

/**
 * mutex_destroy (POSIX) — Destrói o mutex e libera recursos internos.
 *
 * O mutex não deve estar bloqueado quando esta função for chamada.
 */
void mutex_destroy(mutex_t *mutex)
{
    pthread_mutex_destroy(mutex);
}

/**
 * mutex_lock (POSIX) — Bloqueia o mutex; suspende se já estiver tomado.
 */
void mutex_lock(mutex_t *mutex)
{
    pthread_mutex_lock(mutex);
}

/**
 * mutex_unlock (POSIX) — Desbloqueia o mutex.
 */
void mutex_unlock(mutex_t *mutex)
{
    pthread_mutex_unlock(mutex);
}

#endif /* _WIN32 */
