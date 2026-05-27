/**
 * thread.h — Abstração de threads e mutex multiplataforma
 *
 * Define uma API portável de criação de threads e de exclusão mútua
 * (mutex) que funciona em POSIX (pthreads) e Windows (WinAPI threads).
 *
 * ─── POSIX (Linux / macOS) ───────────────────────────────────────────────
 *  • thread_t  = pthread_t
 *  • mutex_t   = pthread_mutex_t
 *  • A função de thread recebe void * e retorna void *
 *
 * ─── Windows ─────────────────────────────────────────────────────────────
 *  • thread_t  = HANDLE  (obtido por CreateThread)
 *  • mutex_t   = HANDLE  (obtido por CreateMutex)
 *  • A função de thread recebe void * e retorna DWORD (convenção WINAPI)
 *
 * ─── Macros de portabilidade ──────────────────────────────────────────────
 *  • THREAD_CALL   — convenção de chamada da função de thread
 *                    (WINAPI no Windows, vazio no POSIX)
 *  • THREAD_RETURN — valor de retorno padrão ao encerrar a thread
 *                    (0 no Windows, NULL no POSIX)
 *
 * Exemplo de uso:
 *   static thread_return_t THREAD_CALL minha_thread(void *arg) {
 *       ...
 *       return THREAD_RETURN;
 *   }
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#ifndef KELPSCHAT_THREAD_H
#define KELPSCHAT_THREAD_H

#ifdef _WIN32

    /* ── Windows: WinAPI threads ───────────────────────────────────────── */
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>   /* HANDLE, CreateThread, WaitForSingleObject… */

    /** Handle opaco representando uma thread no Windows. */
    typedef HANDLE thread_t;

    /** Handle opaco representando um mutex no Windows. */
    typedef HANDLE mutex_t;

    /** Tipo do valor de retorno de uma thread no Windows. */
    typedef DWORD thread_return_t;

    /** Convenção de chamada exigida pelo CreateThread. */
    #define THREAD_CALL WINAPI

    /** Valor de retorno padrão ao encerrar uma thread no Windows. */
    #define THREAD_RETURN 0

#else

    /* ── POSIX: pthreads ───────────────────────────────────────────────── */
    #include <pthread.h>   /* pthread_t, pthread_mutex_t, pthread_create… */

    /** Identificador de thread no POSIX. */
    typedef pthread_t thread_t;

    /** Estrutura de mutex no POSIX. */
    typedef pthread_mutex_t mutex_t;

    /** Tipo do valor de retorno de uma thread no POSIX. */
    typedef void *thread_return_t;

    /** No POSIX, threads não têm convenção especial de chamada. */
    #define THREAD_CALL

    /** Valor de retorno padrão ao encerrar uma thread no POSIX. */
    #define THREAD_RETURN NULL

#endif

/**
 * Tipo de função de thread portável.
 * Uso: typedef thread_return_t (THREAD_CALL *thread_fn)(void *arg);
 */
typedef thread_return_t (THREAD_CALL *thread_fn)(void *arg);

/* ── Funções de gerenciamento de threads ─────────────────────────────────── */

/**
 * thread_create — Cria uma nova thread e inicia sua execução.
 *
 * @param thread  Saída: identificador/handle da thread criada.
 * @param fn      Função a ser executada pela nova thread.
 * @param arg     Argumento passado para fn (pode ser NULL).
 * @return        0 em sucesso, -1 em falha.
 */
int thread_create(thread_t *thread, thread_fn fn, void *arg);

/**
 * thread_detach — Marca a thread como destacada (detached).
 *
 * Após o detach, os recursos da thread são liberados automaticamente
 * quando ela termina. Não é possível esperar por uma thread destacada
 * com thread_join().
 *
 * @param thread  Thread a destacar.
 */
void thread_detach(thread_t thread);

/**
 * thread_join — Aguarda o encerramento de uma thread.
 *
 * Bloqueia o chamador até que a thread especificada termine.
 * Libera o handle/identificador após a espera.
 *
 * @param thread  Thread a aguardar.
 */
void thread_join(thread_t thread);

/* ── Funções de mutex (exclusão mútua) ───────────────────────────────────── */

/**
 * mutex_init — Inicializa um mutex no estado desbloqueado.
 *
 * @param mutex  Ponteiro para o mutex a inicializar.
 * @return       0 em sucesso, -1 em falha.
 */
int mutex_init(mutex_t *mutex);

/**
 * mutex_destroy — Libera os recursos associados ao mutex.
 *
 * Deve ser chamado quando o mutex não for mais necessário.
 *
 * @param mutex  Ponteiro para o mutex a destruir.
 */
void mutex_destroy(mutex_t *mutex);

/**
 * mutex_lock — Adquire o mutex (bloqueia se já estiver tomado).
 *
 * A thread chamadora é suspensa até que o mutex fique disponível.
 * Evitar deadlock: nunca adquira dois mutexes ao mesmo tempo sem uma
 * ordem determinística de aquisição.
 *
 * @param mutex  Ponteiro para o mutex a bloquear.
 */
void mutex_lock(mutex_t *mutex);

/**
 * mutex_unlock — Libera o mutex permitindo que outra thread o adquira.
 *
 * Deve ser chamado pela mesma thread que chamou mutex_lock().
 *
 * @param mutex  Ponteiro para o mutex a desbloquear.
 */
void mutex_unlock(mutex_t *mutex);

#endif /* KELPSCHAT_THREAD_H */
